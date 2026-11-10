#include "chat/user_manager.hpp"
#include "chat/external_services.hpp"
#include "chat/storage.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

namespace chat {

namespace {

inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (~x & z);
}

inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

inline uint32_t ep0(uint32_t x) {
    return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22);
}

inline uint32_t ep1(uint32_t x) {
    return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25);
}

inline uint32_t sig0(uint32_t x) {
    return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
}

inline uint32_t sig1(uint32_t x) {
    return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10);
}

std::string sha256_hex(const std::string& input) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };

    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) {
        msg.push_back(0x00);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xff));
    }

    uint32_t H[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t W[64];
        for (int i = 0; i < 16; ++i) {
            W[i] = (static_cast<uint32_t>(msg[chunk + i * 4]) << 24) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 2]) << 8) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            W[i] = sig1(W[i - 2]) + W[i - 7] + sig0(W[i - 15]) + W[i - 16];
        }

        uint32_t a = H[0], b = H[1], c = H[2], d = H[3];
        uint32_t e = H[4], f = H[5], g = H[6], h = H[7];

        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = h + ep1(e) + ch(e, f, g) + K[i] + W[i];
            uint32_t t2 = ep0(a) + maj(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }

        H[0] += a; H[1] += b; H[2] += c; H[3] += d;
        H[4] += e; H[5] += f; H[6] += g; H[7] += h;
    }

    std::ostringstream oss;
    for (int i = 0; i < 8; ++i) {
        oss << std::hex << std::setfill('0') << std::setw(8) << H[i];
    }
    return oss.str();
}

std::vector<uint8_t> secure_random_bytes(size_t length) {
    std::vector<uint8_t> bytes(length);
#ifdef _WIN32
    if (length <= static_cast<size_t>(std::numeric_limits<ULONG>::max()) &&
        BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(length),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
        return bytes;
    }
#else
    size_t offset = 0;
    while (offset < length) {
        const ssize_t count = ::getrandom(bytes.data() + offset, length - offset, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        offset += static_cast<size_t>(count);
    }
    if (offset == length) return bytes;
#endif
    // 极少数不支持系统随机 API 的环境使用 random_device 作为兼容兜底。
    std::random_device fallback;
    for (auto& byte : bytes) byte = static_cast<uint8_t>(fallback());
    return bytes;
}

std::string random_hex(size_t length) {
    static const char hex_digits[] = "0123456789abcdef";
    const auto bytes = secure_random_bytes(length);
    std::string s;
    s.reserve(length);
    for (size_t i = 0; i < length; ++i) {
        s.push_back(hex_digits[bytes[i] & 0x0f]);
    }
    return s;
}

std::vector<uint8_t> hex_to_bytes(std::string_view hex) {
    auto nibble = [](char c) -> uint8_t {
        if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
        return 0;
    };
    std::vector<uint8_t> bytes;
    if (hex.size() % 2 != 0) return bytes;
    bytes.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        bytes.push_back(static_cast<uint8_t>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    }
    return bytes;
}

std::string bytes_to_hex(const std::vector<uint8_t>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const uint8_t byte : bytes) {
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0f]);
    }
    return out;
}

std::vector<uint8_t> sha256_bytes(const std::vector<uint8_t>& input) {
    return hex_to_bytes(sha256_hex(std::string(input.begin(), input.end())));
}

std::vector<uint8_t> hmac_sha256(const std::vector<uint8_t>& key,
                                 const std::vector<uint8_t>& message) {
    constexpr size_t kBlockSize = 64;
    std::vector<uint8_t> normalized_key = key;
    if (normalized_key.size() > kBlockSize) normalized_key = sha256_bytes(normalized_key);
    normalized_key.resize(kBlockSize, 0);

    std::vector<uint8_t> inner(kBlockSize);
    std::vector<uint8_t> outer(kBlockSize);
    for (size_t i = 0; i < kBlockSize; ++i) {
        inner[i] = static_cast<uint8_t>(normalized_key[i] ^ 0x36);
        outer[i] = static_cast<uint8_t>(normalized_key[i] ^ 0x5c);
    }
    inner.insert(inner.end(), message.begin(), message.end());
    const auto inner_hash = sha256_bytes(inner);
    outer.insert(outer.end(), inner_hash.begin(), inner_hash.end());
    return sha256_bytes(outer);
}

std::string pbkdf2_sha256(const std::string& password, const std::string& salt,
                          uint32_t iterations) {
    const std::vector<uint8_t> key(password.begin(), password.end());
    std::vector<uint8_t> block(salt.begin(), salt.end());
    block.insert(block.end(), {0, 0, 0, 1}); // PBKDF2 block index 1, big-endian
    std::vector<uint8_t> u = hmac_sha256(key, block);
    std::vector<uint8_t> result = u;
    for (uint32_t i = 1; i < iterations; ++i) {
        u = hmac_sha256(key, u);
        for (size_t j = 0; j < result.size(); ++j) result[j] ^= u[j];
    }
    return bytes_to_hex(result);
}

bool constant_time_equal(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < lhs.size(); ++i) {
        diff |= static_cast<unsigned char>(lhs[i] ^ rhs[i]);
    }
    return diff == 0;
}

constexpr uint32_t kPasswordIterations = 120000;
constexpr std::string_view kPasswordPrefix = "pbkdf2_sha256$";
constexpr std::string_view kRecoveryPrefix = "sha256$";

std::string hash_password(const std::string& password, const std::string& salt) {
    return std::string(kPasswordPrefix) + std::to_string(kPasswordIterations) + "$" +
           pbkdf2_sha256(password, salt, kPasswordIterations);
}

bool verify_password(const std::string& password, const std::string& salt,
                     const std::string& stored_hash, bool& legacy_hash) {
    legacy_hash = stored_hash.rfind(kPasswordPrefix, 0) != 0;
    if (legacy_hash) {
        return constant_time_equal(sha256_hex(password + salt), stored_hash);
    }
    const size_t iterations_end = stored_hash.find('$', kPasswordPrefix.size());
    if (iterations_end == std::string::npos) return false;
    uint32_t iterations = 0;
    try {
        iterations = static_cast<uint32_t>(std::stoul(
            stored_hash.substr(kPasswordPrefix.size(), iterations_end - kPasswordPrefix.size())));
    } catch (...) {
        return false;
    }
    if (iterations == 0 || iterations > 1000000) return false;
    const std::string expected = pbkdf2_sha256(password, salt, iterations);
    return constant_time_equal(expected, stored_hash.substr(iterations_end + 1));
}

std::string normalize_recovery_key(std::string_view key) {
    std::string norm;
    norm.reserve(key.size());
    for (char c : key) {
        if (c != '-' && c != ' ' && !std::isspace(static_cast<unsigned char>(c))) {
            norm.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    return norm;
}

bool keys_match(std::string_view stored, std::string_view provided) {
    auto norm_p = normalize_recovery_key(provided);
    if (norm_p.empty()) return false;
    if (stored.rfind(kRecoveryPrefix, 0) == 0) {
        return constant_time_equal(stored.substr(kRecoveryPrefix.size()), sha256_hex(norm_p));
    }
    auto norm_s = normalize_recovery_key(stored);
    if (norm_s.empty()) return false;
    if (norm_s == norm_p) return true;
    if (norm_s.rfind("REC", 0) == 0 && norm_s.substr(3) == norm_p) return true;
    if (norm_p.rfind("REC", 0) == 0 && norm_p.substr(3) == norm_s) return true;
    return false;
}

std::string hash_recovery_key(std::string_view key) {
    return std::string(kRecoveryPrefix) + sha256_hex(normalize_recovery_key(key));
}

} // namespace

std::string UserManager::generate_recovery_key() {
    static const char charset[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    const size_t max_idx = sizeof(charset) - 2;
    const auto random = secure_random_bytes(8);

    std::string key = "REC-";
    for (int i = 0; i < 4; ++i) key += charset[random[i] % max_idx];
    key += '-';
    for (int i = 4; i < 8; ++i) key += charset[random[i] % max_idx];
    return key;
}

UserManager::UserManager(std::string accounts_file)
    : accounts_file_(std::move(accounts_file)) {
    load_accounts_locked();
}

void UserManager::set_storage(StorageManager* storage) {
    std::lock_guard<std::mutex> lock(mutex_);
    storage_ = storage;
    if (!storage_) return;

    // 从 SQLite 读取用户账号并合并入内存缓存
    auto db_users = storage_->get_all_users();
    for (auto& u : db_users) {
        if (u.recovery_key.empty()) {
            u.recovery_key = hash_recovery_key(generate_recovery_key());
            storage_->save_user(u);
        }
        if (!accounts_.contains(u.username)) {
            accounts_[u.username] = u;
        } else if (accounts_[u.username].recovery_key.empty()) {
            accounts_[u.username].recovery_key = u.recovery_key;
        }
    }
    // 如果内存中有但 SQLite 中没有，则同步入 SQLite
    for (const auto& [_, acc] : accounts_) {
        storage_->save_user(acc);
    }
}

void UserManager::set_external_services(ExternalServices* external_services) {
    std::lock_guard<std::mutex> lock(mutex_);
    external_services_ = external_services;
    if (!external_services_ || !external_services_->postgres_configured()) return;
    // 首次启用 PostgreSQL 时仅插入本地已有账号，不覆盖其他节点的较新数据。
    for (const auto& [_, account] : accounts_) {
        const auto result = external_services_->create_account(account);
        if (result == ExternalAccountWriteResult::unavailable) {
            std::cerr << "[PostgreSQL] local account migration deferred: service unavailable\n";
            break;
        }
        if (result == ExternalAccountWriteResult::conflict) {
            const auto shared = external_services_->load_account(account.username);
            if (shared.status == ExternalAccountLookupStatus::found &&
                shared.account.password_hash != account.password_hash) {
                std::cerr << "[PostgreSQL] kept shared credential for existing account: "
                          << account.username << '\n';
            }
        }
    }
}

bool UserManager::refresh_account_locked(const std::string& username,
                                         std::string& err_msg) {
    if (!external_services_ || !external_services_->postgres_configured()) {
        return accounts_.contains(username);
    }
    auto lookup = external_services_->load_account(username);
    if (lookup.status == ExternalAccountLookupStatus::found) {
        accounts_[username] = std::move(lookup.account);
        return true;
    }
    if (lookup.status == ExternalAccountLookupStatus::unavailable) {
        err_msg = "PostgreSQL 账号服务暂时不可用";
        return false;
    }

    err_msg = "用户账号不存在，请先注册";
    return false;
}

std::vector<UserAccount> UserManager::all_accounts() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (external_services_ && external_services_->postgres_configured()) {
        auto snapshot = external_services_->load_accounts();
        if (snapshot.available) return std::move(snapshot.accounts);
    }
    std::vector<UserAccount> result;
    result.reserve(accounts_.size());
    for (const auto& [_, acc] : accounts_) {
        result.push_back(acc);
    }
    return result;
}

void UserManager::load_accounts_locked() {
    if (accounts_file_.empty()) {
        return;
    }
    std::error_code ec;
    if (!std::filesystem::exists(accounts_file_, ec)) {
        return;
    }
    std::ifstream file(accounts_file_);
    if (!file.is_open()) {
        return;
    }
    try {
        json j;
        file >> j;
        if (j.is_array()) {
            for (const auto& item : j) {
                UserAccount acc = UserAccount::from_json(item);
                if (!acc.username.empty()) {
                    if (acc.recovery_key.empty()) {
                        acc.recovery_key = hash_recovery_key(generate_recovery_key());
                    }
                    accounts_[acc.username] = acc;
                }
            }
        }
    } catch (...) {
        // Ignore parse errors on corrupt file
    }
}

void UserManager::save_accounts_locked() {
    if (accounts_file_.empty()) {
        return;
    }
    try {
        const auto parent = std::filesystem::path(accounts_file_).parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent);
        }
        json arr = json::array();
        for (const auto& [_, acc] : accounts_) {
            arr.push_back(acc.to_json());
        }
        std::ofstream file(accounts_file_);
        if (file.is_open()) {
            file << arr.dump(2);
        }
    } catch (...) {
        // Handle filesystem exceptions safely
    }
}

bool UserManager::register_account(const std::string& username,
                                   const std::string& password,
                                   std::string& err_msg,
                                   std::string* out_recovery_key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (username.empty() || username.size() > 32) {
        err_msg = "用户名长度必须在 1 到 32 个字符之间";
        return false;
    }
    if (password.size() < 8) {
        err_msg = "密码长度至少需要 8 个字符";
        return false;
    }
    const bool postgres_accounts = external_services_ &&
                                   external_services_->postgres_configured();
    if (!postgres_accounts && accounts_.contains(username)) {
        err_msg = "用户名已被注册，请直接登录";
        return false;
    }

    std::string salt = random_hex(16);
    std::string hash = hash_password(password, salt);
    std::string recovery_key = generate_recovery_key();
    int64_t now = now_ms();

    UserAccount acc{
        .username = username,
        .password_hash = hash,
        .salt = salt,
        .created_at = now,
        .last_login = now,
        .recovery_key = hash_recovery_key(recovery_key)
    };
    if (postgres_accounts) {
        const auto result = external_services_->create_account(acc);
        if (result == ExternalAccountWriteResult::conflict) {
            err_msg = "用户名已被注册，请直接登录";
            return false;
        }
        if (result != ExternalAccountWriteResult::success) {
            err_msg = "PostgreSQL 账号服务暂时不可用，注册未完成";
            return false;
        }
    }
    accounts_[username] = acc;
    if (storage_) {
        storage_->save_user(acc);
    }
    save_accounts_locked();
    if (out_recovery_key) {
        *out_recovery_key = recovery_key;
    }
    return true;
}

bool UserManager::authenticate_account(const std::string& username,
                                       const std::string& password,
                                       std::string& err_msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!refresh_account_locked(username, err_msg)) return false;
    auto it = accounts_.find(username);
    if (it == accounts_.end()) {
        err_msg = "用户账号不存在，请先注册";
        return false;
    }

    bool legacy_hash = false;
    if (!verify_password(password, it->second.salt, it->second.password_hash, legacy_hash)) {
        err_msg = "密码错误，请重试";
        return false;
    }

    UserAccount updated = it->second;
    // 旧账号在首次成功登录时无感升级到带迭代次数的 PBKDF2 格式。
    if (legacy_hash) {
        const std::string new_salt = random_hex(32);
        updated.salt = new_salt;
        updated.password_hash = hash_password(password, new_salt);
    }

    const int64_t now = now_ms();
    updated.last_login = now;
    if (external_services_ && external_services_->postgres_configured() &&
        !external_services_->update_account(updated)) {
        err_msg = "PostgreSQL 账号服务暂时不可用，登录未完成";
        return false;
    }
    it->second = updated;
    if (storage_) storage_->save_user(updated);
    save_accounts_locked();
    return true;
}

bool UserManager::reset_password(const std::string& username,
                                 const std::string& new_password,
                                 std::string& err_msg) {
    if (new_password.size() < 8) {
        err_msg = "密码长度至少需要 8 个字符";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!refresh_account_locked(username, err_msg)) return false;
    auto it = accounts_.find(username);
    if (it == accounts_.end()) {
        err_msg = "用户账号不存在";
        return false;
    }
    if (!revoke_user_tokens_locked(username)) {
        err_msg = "Redis 会话服务暂时不可用，密码未修改";
        return false;
    }

    UserAccount updated = it->second;
    updated.salt = random_hex(16);
    updated.password_hash = hash_password(new_password, updated.salt);
    if (external_services_ && external_services_->postgres_configured() &&
        !external_services_->update_account(updated)) {
        err_msg = "PostgreSQL 账号服务暂时不可用，密码未修改";
        return false;
    }
    it->second = updated;
    if (storage_) {
        storage_->save_user(updated);
    }
    save_accounts_locked();
    return true;
}

bool UserManager::verify_and_reset_password(const std::string& username,
                                            const std::string& recovery_key,
                                            const std::string& new_password,
                                            std::string& err_msg) {
    if (new_password.size() < 8) {
        err_msg = "新密码长度至少需要 8 个字符";
        return false;
    }
    if (recovery_key.empty()) {
        err_msg = "密保恢复码不能为空";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!refresh_account_locked(username, err_msg)) return false;
    auto it = accounts_.find(username);
    if (it == accounts_.end()) {
        err_msg = "用户账号不存在";
        return false;
    }
    if (it->second.recovery_key.empty() || !keys_match(it->second.recovery_key, recovery_key)) {
        err_msg = "密保恢复码不匹配，请核对后重试";
        return false;
    }
    if (!revoke_user_tokens_locked(username)) {
        err_msg = "Redis 会话服务暂时不可用，密码未修改";
        return false;
    }

    UserAccount updated = it->second;
    updated.salt = random_hex(16);
    // 旧明文恢复码验证成功后也立即升级为不可逆哈希。
    if (updated.recovery_key.rfind(kRecoveryPrefix, 0) != 0) {
        updated.recovery_key = hash_recovery_key(recovery_key);
    }
    updated.password_hash = hash_password(new_password, updated.salt);
    if (external_services_ && external_services_->postgres_configured() &&
        !external_services_->update_account(updated)) {
        err_msg = "PostgreSQL 账号服务暂时不可用，密码未修改";
        return false;
    }
    it->second = updated;
    if (storage_) {
        storage_->save_user(updated);
    }
    save_accounts_locked();

    return true;
}

std::string UserManager::get_recovery_key(const std::string& username) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = accounts_.find(username);
    if (it != accounts_.end()) {
        // 新账号只保存不可逆哈希；恢复码只能在注册成功时展示一次。
        if (it->second.recovery_key.rfind(kRecoveryPrefix, 0) == 0) return "";
        return it->second.recovery_key;
    }
    return "";
}

bool UserManager::delete_account(const std::string& username, std::string& err_msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!refresh_account_locked(username, err_msg)) return false;
    auto it = accounts_.find(username);
    if (it == accounts_.end()) {
        err_msg = "用户账号不存在";
        return false;
    }
    if (!revoke_user_tokens_locked(username)) {
        err_msg = "Redis 会话服务暂时不可用，账号未删除";
        return false;
    }
    if (storage_ && !storage_->delete_user(username)) {
        err_msg = "本地账号存储删除失败，账号未删除";
        return false;
    }
    if (external_services_ && external_services_->postgres_configured() &&
        !external_services_->delete_account(username)) {
        if (storage_) storage_->save_user(it->second);
        err_msg = "PostgreSQL 账号服务暂时不可用，账号未删除";
        return false;
    }
    accounts_.erase(it);
    save_accounts_locked();

    return true;
}

bool UserManager::has_account(const std::string& username) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (external_services_ && external_services_->postgres_configured()) {
        const auto lookup = external_services_->load_account(username);
        if (lookup.status == ExternalAccountLookupStatus::found) return true;
        if (lookup.status == ExternalAccountLookupStatus::not_found) return false;
        // PostgreSQL 故障时保守拒绝匿名占用，避免冒用已有账号昵称。
        return true;
    }
    return accounts_.contains(username);
}

size_t UserManager::account_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (external_services_ && external_services_->postgres_configured()) {
        const auto count = external_services_->account_count();
        if (count.available) return count.count;
    }
    return accounts_.size();
}

std::string UserManager::issue_token(const std::string& username, bool account_authenticated) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string token = random_hex(32);
    if (account_authenticated) token.insert(0, "account_");
    constexpr int kTokenTtlSeconds = 7 * 24 * 60 * 60;
    if (external_services_ && external_services_->redis_configured() &&
        !external_services_->store_session(token, username, kTokenTtlSeconds)) {
        return {};
    }
    tokens_[token] = username;
    // 默认 7 天有效期
    token_expiry_[token] = now_ms() + (static_cast<int64_t>(kTokenTtlSeconds) * 1000LL);
    return token;
}

std::string UserManager::verify_token(const std::string& token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (token.empty()) {
        return {};
    }
    // Redis 配置后作为会话权威源，确保其他节点的注销/改密即时生效。
    if (external_services_ && external_services_->redis_configured()) {
        return external_services_->verify_session(token);
    }
    auto it = tokens_.find(token);
    if (it == tokens_.end()) {
        return {};
    }
    auto exp_it = token_expiry_.find(token);
    if (exp_it != token_expiry_.end() && exp_it->second < now_ms()) {
        // Expired
        tokens_.erase(it);
        token_expiry_.erase(exp_it);
        return {};
    }
    return it->second;
}

void UserManager::revoke_token(const std::string& token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (external_services_ && external_services_->redis_configured()) {
        (void)external_services_->revoke_session(token);
    }
    tokens_.erase(token);
    token_expiry_.erase(token);
}

bool UserManager::revoke_user_tokens_locked(const std::string& username) {
    if (external_services_ && external_services_->redis_configured()) {
        if (!external_services_->revoke_user_sessions(username)) return false;
    }
    for (auto t_it = tokens_.begin(); t_it != tokens_.end(); ) {
        if (t_it->second == username) {
            token_expiry_.erase(t_it->first);
            t_it = tokens_.erase(t_it);
        } else {
            ++t_it;
        }
    }
    return true;
}

bool UserManager::user_online(const std::string& nickname, const std::string& address) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (nickname.empty() || users_.contains(nickname)) {
        return false;
    }
    int64_t ts = now_ms();
    users_[nickname] = OnlineUser{nickname, address, ts};
    online_since_[nickname] = ts;
    return true;
}

bool UserManager::user_offline(const std::string& nickname) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = users_.find(nickname);
    if (it == users_.end()) {
        return false;
    }
    users_.erase(it);
    online_since_.erase(nickname);
    return true;
}

bool UserManager::is_online(const std::string& nickname) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return users_.contains(nickname);
}

std::vector<OnlineUser> UserManager::online_users() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<OnlineUser> result;
    result.reserve(users_.size());
    for (const auto& [_, u] : users_) {
        result.push_back(u);
    }
    return result;
}

size_t UserManager::online_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return users_.size();
}

void UserManager::log_online(const OnlineUser& u) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::cout << "[上线] " << u.nickname << " (" << u.address << ") at " << u.connect_ts << "\n";
}

void UserManager::log_offline(const std::string& nickname, int64_t duration_ms) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = users_.find(nickname);
    if (it != users_.end()) {
        std::cout << "[离线] " << nickname << " (" << it->second.address << ")，在线时长 " << (duration_ms / 1000) << "s\n";
    } else {
        std::cout << "[离线] " << nickname << "，在线时长 " << (duration_ms / 1000) << "s\n";
    }
}

bool UserManager::upsert_replicated_account(const UserAccount& account) {
    if (account.username.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    accounts_[account.username] = account;
    if (storage_) {
        storage_->save_user(account);
    }
    save_accounts_locked();
    std::cout << "[Cluster] 同步对等节点账号成功: " << account.username << '\n';
    return true;
}

bool UserManager::remove_replicated_account(const std::string& username) {
    if (username.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    accounts_.erase(username);
    if (storage_) {
        storage_->delete_user(username);
    }
    save_accounts_locked();
    std::cout << "[Cluster] 同步对等节点删除账号成功: " << username << '\n';
    return true;
}

std::optional<UserAccount> UserManager::get_account(const std::string& username) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = accounts_.find(username);
    if (it != accounts_.end()) {
        return it->second;
    }
    return std::nullopt;
}

void UserManager::update_remote_presence(const std::string& node_id, const std::string& username, bool online) {
    if (node_id.empty() || username.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (online) {
        remote_presence_[node_id].insert(username);
    } else {
        remote_presence_[node_id].erase(username);
    }
}

std::vector<OnlineUser> UserManager::cluster_online_users() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<OnlineUser> result;
    std::unordered_set<std::string> seen;

    // 1. 本地直连用户
    for (const auto& [_, u] : users_) {
        result.push_back(u);
        seen.insert(u.nickname);
    }

    // 2. 远端对等节点在线用户
    for (const auto& [node_id, user_set] : remote_presence_) {
        for (const auto& uname : user_set) {
            if (!seen.contains(uname)) {
                OnlineUser ru;
                ru.nickname = uname;
                ru.address = "remote@" + node_id;
                ru.connect_ts = now_ms();
                result.push_back(ru);
                seen.insert(uname);
            }
        }
    }
    return result;
}

size_t UserManager::cluster_online_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_set<std::string> seen;
    for (const auto& [uname, _] : users_) seen.insert(uname);
    for (const auto& [_, user_set] : remote_presence_) {
        for (const auto& uname : user_set) seen.insert(uname);
    }
    return seen.size();
}

} // namespace chat
