# Chatroom - C++20 WebSocket Chat Server
# Build with mingw32-make -j4
# Produces build/chatroom_server.exe

CXX      ?= g++
CC       ?= gcc
CXXFLAGS ?= -std=c++20 -Wall -Wextra -O2
CPPFLAGS ?= -Iinclude -Ithird_party
DEPFLAGS := -MMD -MP

ifeq ($(OS),Windows_NT)
  EXE := .exe
  CPPFLAGS += -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
  PLATFORM_LIBS := -lws2_32 -lbcrypt -lpthread
  WINDOWS_TARGETS := $(APPTGT) $(ADMINTGT)
else
  EXE :=
  PLATFORM_LIBS := -lpthread -ldl
  WINDOWS_TARGETS :=
endif

ifeq ($(DISTRIBUTED_BACKENDS),1)
  CPPFLAGS += -DCHATROOM_WITH_DISTRIBUTED_BACKENDS $(shell pkg-config --cflags libpq hiredis)
  PLATFORM_LIBS += $(shell pkg-config --libs libpq hiredis)
endif

TARGET   := build/chatroom_server_v2$(EXE)
TESTTGT  := build/chatroom_tests$(EXE)
APPTGT   := build/ChatroomApp.exe
ADMINTGT := build/ChatroomAdminApp.exe
.DEFAULT_GOAL := all

SRCS := src/main.cpp src/server.cpp src/tcp_server.cpp src/ai_client.cpp src/user_manager.cpp src/ws_handler.cpp src/storage.cpp src/rate_limiter.cpp src/cluster_manager.cpp src/external_services.cpp
OBJS := $(SRCS:src/%.cpp=build/%.o)
SQLITEOBJ := build/sqlite3.o

TESTSRCS := tests/unit_tests.cpp src/user_manager.cpp src/ws_handler.cpp src/storage.cpp src/rate_limiter.cpp src/cluster_manager.cpp src/external_services.cpp
TESTOBJS := build/unit_tests.o build/user_manager.o build/ws_handler.o build/storage.o build/rate_limiter.o build/cluster_manager.o build/external_services.o $(SQLITEOBJ)
DEPS := $(patsubst %.o,%.d,$(filter-out $(SQLITEOBJ),$(sort $(OBJS) $(TESTOBJS))))

-include $(DEPS)

# 手动把 src 下的测试依赖源编译成 build/*.o
build/user_manager.o: src/user_manager.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/ws_handler.o: src/ws_handler.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/storage.o: src/storage.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/rate_limiter.o: src/rate_limiter.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/cluster_manager.o: src/cluster_manager.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/external_services.o: src/external_services.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(SQLITEOBJ): third_party/sqlite3.c | build
	$(CC) -O2 -c $< -o $@

.PHONY: all server app admin clean test run e2e

all: $(TARGET) $(WINDOWS_TARGETS)

server: $(TARGET)

app: $(APPTGT)

admin: $(ADMINTGT)

build:
	@mkdir -p build

build/%.o: src/%.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

build/%.o: tests/%.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(TARGET): $(OBJS) $(SQLITEOBJ)
	$(CXX) $(OBJS) $(SQLITEOBJ) $(LDFLAGS) $(PLATFORM_LIBS) -o $(TARGET)

$(APPTGT): src/launcher.cpp | build
	$(CXX) -std=c++20 -O2 -mwindows src/launcher.cpp -lws2_32 -lshell32 -o $(APPTGT)

$(ADMINTGT): src/admin_launcher.cpp | build
	$(CXX) -std=c++20 -O2 -mwindows src/admin_launcher.cpp -lws2_32 -lshell32 -o $(ADMINTGT)

$(TESTTGT): $(TESTOBJS)
	$(CXX) $(TESTOBJS) $(LDFLAGS) $(PLATFORM_LIBS) -o $(TESTTGT)

clean:
	@rm -rf build

test: $(TESTTGT)
	./$(TESTTGT)

e2e: $(TARGET)
	python tests/e2e_test.py

run: $(TARGET)
	./$(TARGET)
