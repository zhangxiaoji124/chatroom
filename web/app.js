"use strict";

const loginView = document.querySelector("#login-view");
const chatView = document.querySelector("#chat-view");
const loginForm = document.querySelector("#login-form");
const nicknameInput = document.querySelector("#nickname-input");
const loginButton = document.querySelector("#login-button");
const loginError = document.querySelector("#login-error");
const currentUser = document.querySelector("#current-user");
const onlineCount = document.querySelector("#online-count");
const connectionDot = document.querySelector("#connection-dot");
const connectionBanner = document.querySelector("#connection-banner");
const connectionMessage = document.querySelector("#connection-message");
const retryButton = document.querySelector("#retry-button");
const messages = document.querySelector("#messages");
const currentChannel = document.querySelector("#current-channel");
const globalChannelButton = document.querySelector("#global-channel-button");
const groupToggleButton = document.querySelector("#group-toggle-button");
const groupCount = document.querySelector("#group-count");
const groupPanel = document.querySelector("#group-panel");
const groupForm = document.querySelector("#group-form");
const groupNameInput = document.querySelector("#group-name-input");
const joinGroupButton = document.querySelector("#join-group-button");
const groupFeedback = document.querySelector("#group-feedback");
const joinedGroups = document.querySelector("#joined-groups");
const userListContainer = document.querySelector("#user-list-container");
const globalUserItem = document.querySelector("#user-item-global");
const messageForm = document.querySelector("#message-form");
const messageInput = document.querySelector("#message-input");
const sendButton = document.querySelector("#send-button");
const voiceButton = document.querySelector("#voice-button");
const voiceFileInput = document.querySelector("#voice-file-input");
const voiceFeedback = document.querySelector("#voice-feedback");
const stickerButton = document.querySelector("#sticker-button");
const stickerPanel = document.querySelector("#sticker-panel");
const stickerBuiltins = document.querySelector("#sticker-builtins");
const stickerCustom = document.querySelector("#sticker-custom");
const stickerAdd = document.querySelector("#sticker-add");
const stickerManage = document.querySelector("#sticker-manage");
const stickerFile = document.querySelector("#sticker-file");
const stickerStatus = document.querySelector("#sticker-status");
const themeToggle = document.querySelector("#theme-toggle");
const themeColorMeta = document.querySelector('meta[name="theme-color"]');

// 升级新增 DOM 节点
const pwaInstallButton = document.querySelector("#pwa-install-button");
const notificationToggle = document.querySelector("#notification-toggle");
const soundToggle = document.querySelector("#sound-toggle");
const replyBanner = document.querySelector("#reply-banner");
const replyToUser = document.querySelector("#reply-to-user");
const replyToText = document.querySelector("#reply-to-text");
const cancelReplyButton = document.querySelector("#cancel-reply-button");
const fileButton = document.querySelector("#file-button");
const chatFileInput = document.querySelector("#chat-file-input");
const imageButton = document.querySelector("#image-button");
const imageFileInput = document.querySelector("#image-file-input");
const typingIndicator = document.querySelector("#typing-indicator");
const typingText = document.querySelector("#typing-text");
const imageLightbox = document.querySelector("#image-lightbox");
const lightboxImg = document.querySelector("#lightbox-img");
const lightboxDownload = document.querySelector("#lightbox-download");
const lightboxClose = document.querySelector("#lightbox-close");

// 认证与会话管理 DOM 节点
const tabLogin = document.querySelector("#tab-login");
const tabRegister = document.querySelector("#tab-register");
const tabGuest = document.querySelector("#tab-guest");
const passwordGroup = document.querySelector("#password-group");
const passwordInput = document.querySelector("#password-input");
const loginButtonText = document.querySelector("#login-button-text");
const nicknameLabel = document.querySelector("#nickname-label");
const logoutButton = document.querySelector("#logout-button");
const forgotPasswordLink = document.querySelector("#forgot-password-link");

// 密保恢复码与重置密码模态弹窗 DOM
const recoveryKeyModal = document.querySelector("#recovery-key-modal");
const displayRecoveryKey = document.querySelector("#display-recovery-key");
const copyRecoveryKeyBtn = document.querySelector("#copy-recovery-key-btn");
const copyRecoveryFeedback = document.querySelector("#copy-recovery-feedback");
const closeRecoveryModalBtn = document.querySelector("#close-recovery-modal-btn");

const resetPasswordModal = document.querySelector("#reset-password-modal");
const resetPasswordForm = document.querySelector("#reset-password-form");
const resetUsernameInput = document.querySelector("#reset-username-input");
const resetKeyInput = document.querySelector("#reset-key-input");
const resetNewpassInput = document.querySelector("#reset-newpass-input");
const resetPasswordError = document.querySelector("#reset-password-error");
const resetPasswordSuccess = document.querySelector("#reset-password-success");
const cancelResetBtn = document.querySelector("#cancel-reset-btn");
const submitResetBtn = document.querySelector("#submit-reset-btn");

let currentAuthMode = "login"; // "login" | "register" | "guest" | "token"
let currentPassword = "";
let sessionToken = localStorage.getItem("chatroom_token") || "";
let mediaNodePort = null;
let mediaNodeId = "";
const pendingAckTimers = new Map();

let desktopNotificationEnabled = localStorage.getItem("chatroom_notify") === "enabled";
let deferredInstallPrompt = null;

const MAX_RETRIES = 5;
const CONNECTION_TIMEOUT_MS = 10_000;
const STATUS_INTERVAL_MS = 10_000;
const HISTORY_LIMIT = 50;
const MAX_TEXTAREA_HEIGHT = 132;
const MIN_RECORDING_MS = 500;
const MAX_RECORDING_MS = 60_000;
const FALLBACK_STICKERS = [
  { key: "happy", emoji: "😄" },
  { key: "sad", emoji: "😢" },
  { key: "like", emoji: "👍" },
  { key: "angry", emoji: "😠" },
  { key: "wow", emoji: "😮" },
];
const ALLOWED_STICKER_KEYS = new Set(FALLBACK_STICKERS.map(({ key }) => key));

let socket = null;
let nickname = "";
let loginPending = false;
let hasJoined = false;
let intentionalClose = false;
let retryCount = 0;
let reconnectTimer = null;
let connectionTimer = null;
let connectionBannerTimer = null;
let statusTimer = null;
let historyLoading = false;
let historyLoaded = false;
let renderFrame = null;
let viewportFrame = null;
let composerEnabled = false;
let voiceBusy = false;
let voiceRequestId = 0;
let recordingSession = null;
let voiceFeedbackTimer = null;
let activeGroup = null;
let activeDm = null;
let activeReplyTo = null; // { id, from, text }
let soundEnabled = localStorage.getItem("chatroom_sound") !== "muted";
let typingSendTimer = 0;
let typingHideTimer = null;
const unreadDmCounts = new Map(); // username -> count
let personalContacts = [];
let incomingFriendRequests = [];
let outgoingFriendRequests = [];
const friendRequestsButton = document.querySelector("#friend-requests-button");
const friendRequestsDialog = document.querySelector("#friend-requests-dialog");
const friendRequestsList = document.querySelector("#friend-requests-list");
const friendRequestsStatus = document.querySelector("#friend-requests-status");
const requestReasonDialog = document.querySelector("#request-reason-dialog");
const requestReasonForm = document.querySelector("#request-reason-form");
const requestReasonInput = document.querySelector("#request-reason-input");
const requestReasonStatus = document.querySelector("#request-reason-status");
let pendingReasonRequest = null;
let stickerMap = new Map(FALLBACK_STICKERS.map(({ key, emoji }) => [key, emoji]));
const messageReactions = new Map(); // msg_id -> Map<emoji, Set<username>>
const joinedGroupNames = new Set();
const loadedGroupHistory = new Set();
const groupRequests = document.querySelector("#group-requests");
const groupDetails = document.querySelector("#group-details");
const groupManageButton = document.querySelector("#group-manage-button");
const groupManageDialog = document.querySelector("#group-manage-dialog");
const groupManageTitle = document.querySelector("#group-manage-title");
const groupManageStatus = document.querySelector("#group-manage-status");
const createGroupButton = document.querySelector("#create-group-button");
let groupAccount = false;
const roleLabel = { owner: "群主", admin: "管理员", member: "成员" };
const messageNodesByChannel = new Map([["global", []]]);
const pendingMessageNodes = [];
const pendingRealtimePayloads = [];
const historyMessageKeys = new Set();
const defaultDocumentTitle = document.title;
const darkModeQuery = window.matchMedia("(prefers-color-scheme: dark)");
let mentionAudioContext = null;
let mentionTitleTimer = null;
let mentionTitleVisible = false;

// ==========================================
// 1. 主题与个性化色彩
// ==========================================

function storedTheme() {
  try {
    const theme = localStorage.getItem("theme");
    return theme === "dark" || theme === "light" ? theme : null;
  } catch {
    return null;
  }
}

function applyTheme(theme, remember = false) {
  const dark = theme === "dark";
  document.documentElement.classList.toggle("dark", dark);
  if (themeToggle) {
    themeToggle.querySelector("span").textContent = dark ? "☀️" : "🌙";
    const label = dark ? "切换到亮色主题" : "切换到暗黑主题";
    themeToggle.setAttribute("aria-label", label);
    themeToggle.title = label;
  }
  themeColorMeta?.setAttribute("content", dark ? "#11131a" : "#f3f5fa");

  if (remember) {
    try {
      localStorage.setItem("theme", theme);
    } catch {}
  }
}

function initializeTheme() {
  applyTheme(storedTheme() || (darkModeQuery.matches ? "dark" : "light"));
}

function getAvatarColor(name) {
  let hash = 0;
  const str = String(name || "用户");
  for (let i = 0; i < str.length; i++) {
    hash = str.charCodeAt(i) + ((hash << 5) - hash);
  }
  const hue = Math.abs(hash) % 360;
  return `linear-gradient(135deg, hsl(${hue}, 70%, 50%), hsl(${(hue + 45) % 360}, 75%, 40%))`;
}

function createAvatarElement(name, size = "sm") {
  const el = document.createElement("div");
  el.className = `user-avatar avatar-${size}`;
  el.style.background = getAvatarColor(name);
  const text = (name || "?").trim();
  el.textContent = text.slice(0, 1).toUpperCase();
  el.title = name;
  return el;
}

// ==========================================
// 2. Web Audio 音效系统
// ==========================================

function updateSoundButton() {
  if (!soundToggle) return;
  soundToggle.classList.toggle("muted", !soundEnabled);
  soundToggle.querySelector("span").textContent = soundEnabled ? "🔊" : "🔇";
  soundToggle.title = soundEnabled ? "提示音：已开启（点击静音）" : "提示音：已静音（点击开启）";
}

function toggleSound() {
  soundEnabled = !soundEnabled;
  try {
    localStorage.setItem("chatroom_sound", soundEnabled ? "enabled" : "muted");
  } catch {}
  updateSoundButton();
  if (soundEnabled) playSendSound();
}

function getAudioContext() {
  const AudioContextClass = window.AudioContext || window.webkitAudioContext;
  if (!AudioContextClass) return null;
  mentionAudioContext ||= new AudioContextClass();
  if (mentionAudioContext.state === "suspended") {
    void mentionAudioContext.resume().catch(() => {});
  }
  return mentionAudioContext;
}

function playSendSound() {
  if (!soundEnabled) return;
  try {
    const ctx = getAudioContext();
    if (!ctx) return;
    const osc = ctx.createOscillator();
    const gain = ctx.createGain();
    const t = ctx.currentTime;
    osc.type = "sine";
    osc.frequency.setValueAtTime(440, t);
    osc.frequency.exponentialRampToValueAtTime(880, t + 0.08);
    gain.gain.setValueAtTime(0.08, t);
    gain.gain.exponentialRampToValueAtTime(0.001, t + 0.08);
    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start(t);
    osc.stop(t + 0.09);
  } catch {}
}

function playReceiveSound() {
  if (!soundEnabled) return;
  try {
    const ctx = getAudioContext();
    if (!ctx) return;
    const osc1 = ctx.createOscillator();
    const osc2 = ctx.createOscillator();
    const gain = ctx.createGain();
    const t = ctx.currentTime;
    osc1.type = "triangle";
    osc2.type = "sine";
    osc1.frequency.setValueAtTime(523.25, t); // C5
    osc2.frequency.setValueAtTime(659.25, t + 0.06); // E5
    gain.gain.setValueAtTime(0.1, t);
    gain.gain.exponentialRampToValueAtTime(0.001, t + 0.22);
    osc1.connect(gain);
    osc2.connect(gain);
    gain.connect(ctx.destination);
    osc1.start(t);
    osc1.stop(t + 0.08);
    osc2.start(t + 0.06);
    osc2.stop(t + 0.22);
  } catch {}
}

function playMentionTone() {
  if (!soundEnabled) return;
  try {
    const ctx = getAudioContext();
    if (!ctx) return;
    const osc = ctx.createOscillator();
    const gain = ctx.createGain();
    const t = ctx.currentTime;
    osc.type = "sine";
    osc.frequency.setValueAtTime(740, t);
    osc.frequency.setValueAtTime(880, t + 0.08);
    gain.gain.setValueAtTime(0.0001, t);
    gain.gain.exponentialRampToValueAtTime(0.12, t + 0.015);
    gain.gain.exponentialRampToValueAtTime(0.0001, t + 0.25);
    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start(t);
    osc.stop(t + 0.26);
  } catch {}
}

// ==========================================
// 3. 时间与标题栏提醒
// ==========================================

function formatMessageTime(date) {
  const now = new Date();
  const sameDay =
    date.getFullYear() === now.getFullYear() &&
    date.getMonth() === now.getMonth() &&
    date.getDate() === now.getDate();
  const hours = String(date.getHours()).padStart(2, "0");
  const minutes = String(date.getMinutes()).padStart(2, "0");
  if (sameDay) return `${hours}:${minutes}`;
  const month = String(date.getMonth() + 1).padStart(2, "0");
  const day = String(date.getDate()).padStart(2, "0");
  return `${month}-${day} ${hours}:${minutes}`;
}

function setMessageTime(time, ts) {
  const date = Number.isFinite(ts) && ts > 0 ? new Date(ts) : new Date();
  time.dateTime = date.toISOString();
  time.textContent = formatMessageTime(date);
  time.title = date.toLocaleString("zh-CN", { hour12: false });
}

function stopMentionTitleAlert() {
  clearInterval(mentionTitleTimer);
  mentionTitleTimer = null;
  mentionTitleVisible = false;
  document.title = defaultDocumentTitle;
}

function startMentionTitleAlert() {
  if (!activeGroup && document.hasFocus()) return;
  if (mentionTitleTimer !== null) return;
  mentionTitleVisible = true;
  document.title = "🔔 @你";
  mentionTitleTimer = setInterval(() => {
    mentionTitleVisible = !mentionTitleVisible;
    document.title = mentionTitleVisible ? "🔔 @你" : defaultDocumentTitle;
  }, 900);
}

// ==========================================
// 3.1 Windows 原生系统桌面通知
// ==========================================

function updateNotificationButton() {
  if (!notificationToggle) return;
  if (!("Notification" in window)) {
    notificationToggle.hidden = true;
    return;
  }
  if (Notification.permission === "denied") {
    notificationToggle.classList.add("denied");
    notificationToggle.title = "系统桌面通知已被浏览器权限拦截（可在地址栏网站设置中允许）";
    notificationToggle.classList.remove("active");
  } else if (Notification.permission === "granted" && desktopNotificationEnabled) {
    notificationToggle.classList.add("active");
    notificationToggle.title = "系统桌面通知：已开启（后台/最小化时接收系统 Toast 弹窗）";
  } else {
    notificationToggle.classList.remove("active");
    notificationToggle.title = "系统桌面通知：未开启（点击开启桌面通知）";
  }
}

async function toggleDesktopNotification() {
  if (!("Notification" in window)) return;
  if (Notification.permission === "default") {
    const perm = await Notification.requestPermission();
    if (perm === "granted") {
      desktopNotificationEnabled = true;
      try {
        localStorage.setItem("chatroom_notify", "enabled");
      } catch {}
      sendDesktopNotification("Chatroom 极客聊天室", "🎉 系统桌面通知已开启！新消息在后台时会自动弹出。");
    }
  } else if (Notification.permission === "granted") {
    desktopNotificationEnabled = !desktopNotificationEnabled;
    try {
      localStorage.setItem("chatroom_notify", desktopNotificationEnabled ? "enabled" : "disabled");
    } catch {}
  }
  updateNotificationButton();
}

function sendDesktopNotification(title, body) {
  if (!("Notification" in window) || Notification.permission !== "granted" || !desktopNotificationEnabled) {
    return;
  }
  if (!document.hidden && document.hasFocus() && !activeGroup && !activeDm) {
    return;
  }
  try {
    const notif = new Notification(title, {
      body: String(body || "").slice(0, 100),
      icon: "/icons/icon-192.png",
      badge: "/icons/icon-192.png",
      tag: "chatroom-msg",
    });
    notif.onclick = () => {
      window.focus();
      notif.close();
    };
  } catch {}
}

// ==========================================
// 4. Markdown & 代码块解析器
// ==========================================

function renderMarkdownContent(text, container) {
  const codeBlockRegex = /```([a-zA-Z0-9_-]*)\n([\s\S]*?)```/g;
  let lastIndex = 0;
  let match;

  while ((match = codeBlockRegex.exec(text)) !== null) {
    if (match.index > lastIndex) {
      const part = text.slice(lastIndex, match.index);
      renderInlineMarkdown(part, container);
    }
    const lang = (match[1] || "code").toLowerCase();
    const code = match[2];

    const block = document.createElement("div");
    block.className = "code-block";

    const header = document.createElement("div");
    header.className = "code-header";
    const langSpan = document.createElement("span");
    langSpan.className = "code-lang";
    langSpan.textContent = lang;

    const copyBtn = document.createElement("button");
    copyBtn.className = "copy-code-button";
    copyBtn.type = "button";
    copyBtn.textContent = "📋 复制";
    copyBtn.addEventListener("click", () => {
      navigator.clipboard?.writeText(code).then(() => {
        copyBtn.textContent = "✓ 已复制!";
        setTimeout(() => { copyBtn.textContent = "📋 复制"; }, 1600);
      });
    });

    header.append(langSpan, copyBtn);
    const pre = document.createElement("pre");
    pre.className = "code-pre";
    const codeEl = document.createElement("code");
    codeEl.textContent = code;
    pre.append(codeEl);
    block.append(header, pre);
    container.append(block);

    lastIndex = match.index + match[0].length;
  }

  if (lastIndex < text.length) {
    const part = text.slice(lastIndex);
    renderInlineMarkdown(part, container);
  }
}

function renderInlineMarkdown(text, container) {
  const lines = text.split("\n");
  lines.forEach((line, index) => {
    if (index > 0) container.append(document.createElement("br"));

    if (line.startsWith("> ")) {
      const bq = document.createElement("blockquote");
      bq.className = "markdown-quote";
      renderFormattedSpans(line.slice(2), bq);
      container.append(bq);
      return;
    }

    renderFormattedSpans(line, container);
  });
}

function renderFormattedSpans(text, container) {
  const tokenRegex = /(`[^`]+`|\*\*[^*]+\*\*|\*[^*]+\*|~~[^~]+~~|https?:\/\/[^\s]+)/g;
  let lastIndex = 0;
  let match;

  while ((match = tokenRegex.exec(text)) !== null) {
    if (match.index > lastIndex) {
      container.append(document.createTextNode(text.slice(lastIndex, match.index)));
    }
    const token = match[0];
    if (token.startsWith("`") && token.endsWith("`")) {
      const codeSpan = document.createElement("code");
      codeSpan.className = "markdown-inline-code";
      codeSpan.textContent = token.slice(1, -1);
      container.append(codeSpan);
    } else if (token.startsWith("**") && token.endsWith("**")) {
      const boldSpan = document.createElement("strong");
      boldSpan.className = "markdown-bold";
      boldSpan.textContent = token.slice(2, -2);
      container.append(boldSpan);
    } else if (token.startsWith("*") && token.endsWith("*")) {
      const italicSpan = document.createElement("em");
      italicSpan.className = "markdown-italic";
      italicSpan.textContent = token.slice(1, -1);
      container.append(italicSpan);
    } else if (token.startsWith("~~") && token.endsWith("~~")) {
      const strikeSpan = document.createElement("del");
      strikeSpan.className = "markdown-strike";
      strikeSpan.textContent = token.slice(2, -2);
      container.append(strikeSpan);
    } else if (token.startsWith("http")) {
      const link = document.createElement("a");
      link.className = "chat-link";
      link.href = token;
      link.target = "_blank";
      link.rel = "noopener noreferrer";
      link.textContent = token;
      container.append(link);
    }
    lastIndex = match.index + token.length;
  }

  if (lastIndex < text.length) {
    container.append(document.createTextNode(text.slice(lastIndex)));
  }
}

// ==========================================
// 5. 引用回复与消息 Reaction
// ==========================================

function setReplyTo(id, user, text) {
  activeReplyTo = { id, from: user, text: (text || "富媒体消息").slice(0, 70) };
  if (replyBanner && replyToUser && replyToText) {
    replyToUser.textContent = user;
    replyToText.textContent = activeReplyTo.text;
    replyBanner.hidden = false;
  }
  messageInput?.focus();
}

function clearReplyTo() {
  activeReplyTo = null;
  if (replyBanner) replyBanner.hidden = true;
}

function renderQuoteBubble(reply_to, container) {
  if (!reply_to || typeof reply_to !== "object") return;
  const quote = document.createElement("div");
  quote.className = "message-quote";
  const author = document.createElement("span");
  author.className = "quote-author";
  author.textContent = `↩ 回复 ${reply_to.from || "用户"}:`;
  const snippet = document.createElement("span");
  snippet.className = "quote-text";
  snippet.textContent = reply_to.text || "";
  quote.append(author, snippet);

  if (reply_to.id) {
    quote.addEventListener("click", () => {
      const target = document.querySelector(`[data-message-id="${reply_to.id}"]`) ||
                     document.getElementById(`msg-${reply_to.id}`);
      if (target) {
        target.scrollIntoView({ behavior: "smooth", block: "center" });
        target.classList.remove("highlight-pulse");
        void target.offsetWidth;
        target.classList.add("highlight-pulse");
      }
    });
  }
  container.append(quote);
}

function createReactionBar(msg_id, authorName, textSnippet) {
  const bar = document.createElement("div");
  bar.className = "reaction-bar";
  const emojis = ["👍", "❤️", "😂", "🔥", "🎉", "🚀"];

  emojis.forEach((emoji) => {
    const btn = document.createElement("button");
    btn.className = "reaction-quick-btn";
    btn.type = "button";
    btn.textContent = emoji;
    btn.title = `回应 ${emoji}`;
    btn.addEventListener("click", (e) => {
      e.stopPropagation();
      sendReaction(msg_id, emoji);
    });
    bar.append(btn);
  });

  const replyBtn = document.createElement("button");
  replyBtn.className = "reaction-quick-btn";
  replyBtn.type = "button";
  replyBtn.textContent = "↩";
  replyBtn.title = "引用回复";
  replyBtn.addEventListener("click", (e) => {
    e.stopPropagation();
    setReplyTo(msg_id, authorName, textSnippet);
  });
  bar.append(replyBtn);

  if (authorName === nickname) {
    const recallBtn = document.createElement("button");
    recallBtn.className = "reaction-quick-btn recall-btn";
    recallBtn.type = "button";
    recallBtn.textContent = "🗑️";
    recallBtn.title = "撤回 (2分钟内)";
    recallBtn.addEventListener("click", (e) => {
      e.stopPropagation();
      if (confirm("确定要撤回这条消息吗？")) {
        sendRecall(msg_id);
      }
    });
    bar.append(recallBtn);
  }

  return bar;
}

function sendRecall(msg_id) {
  if (!socket || socket.readyState !== WebSocket.OPEN) return;
  const payload = {
    type: "recall",
    msg_id,
  };
  if (activeGroup) payload.group = activeGroup;
  if (activeDm) payload.to = activeDm;
  socket.send(JSON.stringify(payload));
}

function handleMessageRecall(msg_id, from) {
  const isMine = from === nickname;
  const tipText = `${isMine ? "你" : from} 撤回了一条消息`;

  const rows = document.querySelectorAll(`[data-message-id="${CSS.escape(msg_id)}"], #msg-${CSS.escape(msg_id)}`);
  for (const row of rows) {
    row.className = "system-message recalled-message-notice";
    row.innerHTML = `<span class="recalled-text">${tipText}</span>`;
  }

  for (const [chKey, nodes] of messageNodesByChannel.entries()) {
    for (let i = 0; i < nodes.length; ++i) {
      if (nodes[i] && (nodes[i].dataset?.messageId === msg_id || nodes[i].id === `msg-${msg_id}`)) {
        const notice = document.createElement("div");
        notice.className = "system-message recalled-message-notice";
        notice.innerHTML = `<span class="recalled-text">${tipText}</span>`;
        nodes[i] = notice;
      }
    }
  }
}

function sendReaction(msg_id, emoji) {
  if (!socket || socket.readyState !== WebSocket.OPEN) return;
  const payload = {
    type: "reaction",
    msg_id,
    emoji,
  };
  if (activeGroup) payload.group = activeGroup;
  if (activeDm) payload.to = activeDm;
  socket.send(JSON.stringify(payload));
}

function renderReactionBadges(msg_id) {
  const container = document.getElementById(`reactions-${msg_id}`);
  if (!container) return;
  container.replaceChildren();

  const msgMap = messageReactions.get(msg_id);
  if (!msgMap || msgMap.size === 0) return;

  for (const [emoji, users] of msgMap.entries()) {
    if (users.size === 0) continue;
    const badge = document.createElement("button");
    badge.className = "reaction-badge";
    const hasMine = users.has(nickname);
    badge.classList.toggle("reacted", hasMine);
    badge.type = "button";
    badge.title = `${[...users].join(", ")} 回应了 ${emoji}`;
    badge.innerHTML = `<span class="badge-emoji">${emoji}</span> <span class="badge-count">${users.size}</span>`;
    badge.addEventListener("click", () => sendReaction(msg_id, emoji));
    container.append(badge);
  }
}

// ==========================================
// 6. 图片灯箱全屏预览
// ==========================================

function openLightbox(url) {
  if (!imageLightbox || !lightboxImg) return;
  lightboxImg.src = url;
  if (lightboxDownload) lightboxDownload.href = url;
  imageLightbox.hidden = false;
}

function closeLightbox() {
  if (!imageLightbox) return;
  imageLightbox.hidden = true;
  if (lightboxImg) lightboxImg.src = "";
}

// ==========================================
// 7. 图片上传与发送
function getMimeTypeForImage(file) {
  if (file.type && file.type.startsWith("image/")) {
    return file.type;
  }
  const name = (file.name || "").toLowerCase();
  if (name.endsWith(".png")) return "image/png";
  if (name.endsWith(".jpg") || name.endsWith(".jpeg")) return "image/jpeg";
  if (name.endsWith(".gif")) return "image/gif";
  if (name.endsWith(".webp")) return "image/webp";
  if (name.endsWith(".svg")) return "image/svg+xml";
  if (name.endsWith(".bmp")) return "image/bmp";
  return "image/png";
}

async function uploadAndSendImage(file) {
  if (!file) {
    showVoiceFeedback("未检测到有效图片", true);
    return;
  }
  if (!hasJoined || socket?.readyState !== WebSocket.OPEN) {
    showVoiceFeedback("未连接到聊天室，图片发送失败", true);
    return;
  }

  const connection = socket;
  const channel = getChannelKey();
  showVoiceFeedback("正在上传图片…");
  try {
    const url = await uploadChatImage(file);
    if (connection !== socket || channel !== getChannelKey()) {
      throw new Error("聊天已切换，请在目标对话重新发送");
    }
    sendChatImage(url);
    showVoiceFeedback("图片已发送");
  } catch (err) {
    showVoiceFeedback(`图片发送失败: ${err.message || "网络异常"}`, true);
  }
}

fileButton.addEventListener("click", () => chatFileInput.click());
function mediaRoute(path, params = {}) {
  const query = new URLSearchParams(params);
  if (mediaNodePort) query.set("node_port", mediaNodePort);
  if (mediaNodeId) query.set("node_id", mediaNodeId);
  return query.size ? path + "?" + query.toString() : path;
}

async function uploadAttachment(blob, params, contentType = "application/octet-stream") {
  const response = await fetch(mediaRoute("/api/upload/file", params), {
    method: "POST",
    headers: { "Content-Type": contentType, Authorization: "Bearer " + sessionToken },
    body: blob,
  });
  const result = await response.json().catch(() => null);
  if (!response.ok || !result?.file_id) {
    throw new Error(result?.error || "附件上传失败（HTTP " + response.status + "）");
  }
  return result.file_id;
}

chatFileInput.addEventListener("change", async () => {
  const file = chatFileInput.files[0];
  chatFileInput.value = "";
  if (!file || !hasJoined || socket?.readyState !== WebSocket.OPEN) return;
  if (!file.size || file.size > 100 * 1024 * 1024) {
    showVoiceFeedback("文件须在 1 字节至 100 MiB 之间", true);
    return;
  }
  const connection = socket;
  const channel = getChannelKey();
  const group = activeGroup;
  const to = activeDm;
  const reply = activeReplyTo;
  fileButton.disabled = true;
  fileButton.textContent = "📎 上传中…";
  try {
    const fileId = await uploadAttachment(file);
    if (connection !== socket || connection.readyState !== WebSocket.OPEN || channel !== getChannelKey()) {
      throw new Error("聊天已切换，请重新选择文件");
    }
    const payload = { type: "file_send", name: file.name, file_id: fileId, msg_id: fileId };
    if (group) payload.group = group;
    if (to) payload.to = to;
    if (reply) payload.reply_to = reply;
    connection.send(JSON.stringify(payload));
    if (reply && activeReplyTo === reply) clearReplyTo();
  } catch (error) {
    showVoiceFeedback(error.message || "文件发送失败", true);
  } finally {
    fileButton.disabled = false;
    fileButton.textContent = "📎 文件";
  }
});

async function uploadChatImage(file) {
  const mimeType = getMimeTypeForImage(file);
  if (file.size > 10 * 1024 * 1024) throw new Error("图片大小不能超过 10 MiB");
  const response = await fetch("/api/upload/image", {
    method: "POST",
    headers: { "Content-Type": mimeType },
    body: file,
  });
  const data = await response.json().catch(() => null);
  if (!response.ok) throw new Error(data?.error || `上传失败 (${response.status})`);
  if (!data?.url) throw new Error("服务器未返回图片地址");
  return data.url;
}

function sendChatImage(url) {
  if (!hasJoined || socket?.readyState !== WebSocket.OPEN) throw new Error("未连接到聊天室");
  const payload = { type: "image_send", url, msg_id: `${Date.now()}_${nickname}` };
  if (activeGroup) payload.group = activeGroup;
  if (activeDm) payload.to = activeDm;
  if (activeReplyTo) payload.reply_to = activeReplyTo;
  socket.send(JSON.stringify(payload));
  if (activeReplyTo) clearReplyTo();
  playSendSound();
}

// ==========================================
// 8. 正在输入提示 (Typing Indicator)
// ==========================================

function notifyTyping() {
  const now = performance.now();
  if (now - typingSendTimer > 2500) {
    typingSendTimer = now;
    if (socket?.readyState === WebSocket.OPEN && hasJoined) {
      const payload = {
        type: "typing",
        channel: activeGroup ? "group" : (activeDm ? "dm" : "global"),
      };
      if (activeGroup) payload.group = activeGroup;
      if (activeDm) payload.to = activeDm;
      socket.send(JSON.stringify(payload));
    }
  }
}

function showTypingIndicator(fromUser) {
  if (!typingIndicator || !typingText) return;
  clearTimeout(typingHideTimer);
  typingText.textContent = `${fromUser} 正在输入...`;
  typingIndicator.hidden = false;
  typingHideTimer = setTimeout(() => {
    typingIndicator.hidden = true;
  }, 3500);
}

// ==========================================
// 9. 斜杠快捷指令 (Slash Commands)
// ==========================================

function executeSlashCommand(text) {
  const trimmed = text.trim();
  if (trimmed === "/help") {
    appendSystemMessage(
      "📖 聊天室快捷指令手册：\n" +
      "• /roll [最大值] — 掷骰子，如 /roll 100\n" +
      "• /clear — 清空当前频道的屏幕消息\n" +
      "• /shrug — 发送 ¯\\_(ツ)_/¯\n" +
      "• /flip — 发送 (╯°□°)╯︵ ┻━┻\n" +
      "• @昵称 — 提及提醒该用户\n" +
      "• 支持 Markdown 代码块语法（```cpp ... ```）\n" +
      "• 支持直接 Ctrl+V 粘贴截图发送图片"
    );
    return true;
  }
  if (trimmed === "/clear") {
    const key = getChannelKey();
    const list = messageNodesByChannel.get(key);
    if (list) list.length = 0;
    messages.replaceChildren(createEmptyState());
    appendSystemMessage("已清空当前屏幕消息");
    return true;
  }
  if (trimmed.startsWith("/roll")) {
    const parts = trimmed.split(/\s+/);
    let max = 100;
    if (parts[1] && !isNaN(parseInt(parts[1], 10))) {
      max = Math.max(1, parseInt(parts[1], 10));
    }
    const val = Math.floor(Math.random() * max) + 1;
    const msg = `🎲 掷出了 ${val} 点 (1-${max})`;
    sendRawChatMessage(msg);
    return true;
  }
  if (trimmed === "/shrug") {
    sendRawChatMessage("¯\\_(ツ)_/¯");
    return true;
  }
  if (trimmed === "/flip") {
    sendRawChatMessage("(╯°□°)╯︵ ┻━┻");
    return true;
  }
  return false;
}

function sendRawChatMessage(text) {
  if (!text || socket?.readyState !== WebSocket.OPEN || !hasJoined) return;
  const payload = {
    text,
    msg_id: `${Date.now()}_${nickname}`,
  };
  if (activeReplyTo) {
    payload.reply_to = activeReplyTo;
    clearReplyTo();
  }

  if (activeDm) {
    payload.type = "dm";
    payload.to = activeDm;
  } else if (activeGroup) {
    payload.type = "group_chat";
    payload.group = activeGroup;
  } else {
    payload.type = "chat";
  }

  socket.send(JSON.stringify(payload));
  playSendSound();
}

// ==========================================
// 10. 视图切换与通道路由
// ==========================================

function setLoginError(message) {
  loginError.textContent = message;
  nicknameInput.setAttribute("aria-invalid", message ? "true" : "false");
}

function setLoginLoading(loading) {
  loginButton.disabled = loading;
  nicknameInput.disabled = loading;
  loginButton.querySelector("span:first-child").textContent = loading
    ? "正在连接…"
    : "进入聊天室";
}

function showChatView() {
  loginView.hidden = true;
  chatView.hidden = false;
  currentUser.textContent = nickname;
  currentUser.title = `当前昵称：${nickname}`;
  setComposerEnabled(true);
  messageInput.focus();
}

function showLoginView(errorMessage = "") {
  resetAssistant();
  stopStatusPolling();
  clearTimeout(reconnectTimer);
  hideConnectionBanner();
  hasJoined = false;
  activeDm = null;
  for (const key of messageNodesByChannel.keys()) {
    if (key.startsWith("dm:")) messageNodesByChannel.delete(key);
  }
  searchInput.value = "";
  searchResultsList.replaceChildren();
  toggleSearchDrawer(false);
  resetGroupsAfterDisconnect();
  loginPending = false;
  chatView.hidden = true;
  loginView.hidden = false;
  setLoginLoading(false);
  setLoginError(errorMessage);
  nicknameInput.focus();
  nicknameInput.select();
}

function getChannelKey() {
  if (activeDm) return `dm:${activeDm}`;
  return activeGroup ? `group:${activeGroup}` : "global";
}

function createEmptyState() {
  const state = document.createElement("div");
  state.className = "empty-state";

  const icon = document.createElement("div");
  icon.className = "empty-icon";
  icon.setAttribute("aria-hidden", "true");
  icon.textContent = activeDm ? "🔒" : "#";

  const title = document.createElement("p");
  title.textContent = activeDm
    ? `与 ${activeDm} 的私聊`
    : activeGroup
      ? `已进入群 ${activeGroup}`
      : "还没有消息";

  const copy = document.createElement("span");
  copy.textContent = activeDm
    ? "私聊消息仅实时传输，不会保存到历史记录"
    : activeGroup
      ? "这是一条独立的群聊频道"
      : "发条消息，开启对话。";

  state.append(icon, title, copy);
  return state;
}

function renderCurrentChannel() {
  const nodes = messageNodesByChannel.get(getChannelKey()) || [];
  messages.replaceChildren(...(nodes.length ? nodes : [createEmptyState()]));
  messages.scrollTop = messages.scrollHeight;
}

function updateChannelUI() {
  const inGroup = Boolean(activeGroup);
  const inDm = Boolean(activeDm);
  currentChannel.textContent = inDm ? `私聊：${activeDm}` : inGroup ? `群 ${activeGroup}` : "全局聊天";
  currentChannel.classList.toggle("group-channel", inGroup);
  currentChannel.classList.toggle("dm-channel", inDm);
  globalChannelButton.hidden = !inGroup && !inDm;
  groupToggleButton.hidden = inDm;
  if (inDm) {
    groupPanel.hidden = true;
    groupToggleButton.setAttribute("aria-expanded", "false");
  }
  messageInput.placeholder = inDm
    ? `私聊 ${activeDm}… (支持 Markdown / 粘贴图片)`
    : inGroup
      ? `发消息到群 ${activeGroup}… (支持 Markdown / 粘贴图片)`
      : "输入消息… (支持 Markdown / 代码块 / 粘贴图片 / /help 指令)";
  stickerButton.disabled = !composerEnabled;
  stickerButton.title = "选择表情包";
  voiceButton.disabled = !composerEnabled || voiceBusy;
  voiceButton.title = navigator.mediaDevices?.getUserMedia && typeof MediaRecorder !== "undefined"
    ? "录制语音" : "选择语音文件";
  chatView.classList.toggle("dm-mode", inDm);
  closeStickerPanel();

  globalUserItem.classList.toggle("active", !inGroup && !inDm);
  for (const button of userListContainer.querySelectorAll("button[data-user]")) {
    button.classList.toggle("active", button.dataset.user === activeDm);
  }

  for (const button of joinedGroups.querySelectorAll("button[data-group]")) {
    button.classList.toggle("active", button.dataset.group === activeGroup);
  }
}

function switchChannel(group = null) {
  if (group && !joinedGroupNames.has(group)) return;
  if ((group !== activeGroup || activeDm) && recordingSession) cancelVoiceRecording();
  activeDm = null;
  activeGroup = group;
  groupManageDialog.close();
  groupManageButton.hidden = !group;
  clearReplyTo();
  const channelKey = group ? `group:${group}` : "global";
  if (!messageNodesByChannel.has(channelKey)) {
    messageNodesByChannel.set(channelKey, []);
  }
  updateChannelUI();
  renderCurrentChannel();
  groupDetails.replaceChildren();
  if (group && !loadedGroupHistory.has(group)) requestGroup("history", group);
  if (!group && document.hasFocus()) stopMentionTitleAlert();
  messageInput.focus();
}

function switchDm(target) {
  if (!target || target === nickname) return;
  if (recordingSession) cancelVoiceRecording();
  activeGroup = null;
  groupManageDialog.close();
  groupManageButton.hidden = true;
  groupDetails.replaceChildren();
  activeDm = target;
  clearReplyTo();

  if (unreadDmCounts.has(target)) {
    unreadDmCounts.delete(target);
    if (socket && socket.readyState === WebSocket.OPEN) {
      socket.send(JSON.stringify({ type: "mark_read", from: target }));
    }
    renderOnlineUsers(personalContacts);
  }

  const channelKey = `dm:${target}`;
  if (!messageNodesByChannel.has(channelKey)) messageNodesByChannel.set(channelKey, []);
  updateChannelUI();
  renderCurrentChannel();
  if (socket?.readyState === WebSocket.OPEN) {
    socket.send(JSON.stringify({ type: "dm_history", peer: target }));
  }
  messageInput.focus();
}

function renderJoinedGroups() {
  joinedGroups.replaceChildren();
  groupCount.textContent = String(joinedGroupNames.size);

  if (!joinedGroupNames.size) {
    const empty = document.createElement("span");
    empty.className = "no-groups";
    empty.textContent = "尚未加入群组";
    joinedGroups.append(empty);
    return;
  }

  for (const group of joinedGroupNames) {
    const button = document.createElement("button");
    button.type = "button";
    button.dataset.group = group;
    button.textContent = group;
    button.title = `进入群 ${group}`;
    button.classList.toggle("active", group === activeGroup);
    button.addEventListener("click", () => switchChannel(group));
    joinedGroups.append(button);
  }
}

function setGroupFeedback(message, isError = false) {
  groupFeedback.textContent = message;
  groupFeedback.classList.toggle("error", isError);
}

function requestGroup(action, name = "", target = "", reason = "") {
  if (hasJoined && socket?.readyState === WebSocket.OPEN) {
    socket.send(JSON.stringify({ type: "group_command", action, name, target, reason }));
  }
}

function groupSection(parent, title, items, render) {
  if (!items.length) return;
  const heading = document.createElement("h3");
  heading.textContent = title;
  parent.append(heading);
  for (const item of items) {
    const line = document.createElement("div");
    line.className = "group-record";
    render(line, item);
    parent.append(line);
  }
}

function renderGroupDetails(payload) {
  groupDetails.replaceChildren();
  const control = (line, label, action, target) => {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = label;
    button.addEventListener("click", () => requestGroup(action, payload.name, target));
    line.append(button);
  };
  groupSection(groupDetails, "待审批申请", payload.pending, (line, applicant) => {
    line.append(applicant.username);
    appendApplicationReason(line, applicant.reason);
    control(line, "同意", "approve", applicant.username);
    control(line, "拒绝", "reject", applicant.username);
  });
  groupSection(groupDetails, `${payload.name} · 群成员`, payload.members, (line, member) => {
    line.append(`${member.username} · ${roleLabel[member.role]}`);
    if (payload.role === "owner" && member.role !== "owner") {
      const admin = member.role === "admin";
      control(line, admin ? "取消管理员" : "设为管理员", admin ? "demote" : "promote", member.username);
    }
  });
}

function handleGroupResult(payload) {
  const { action, name } = payload;
  if (payload.error) {
    setGroupFeedback(payload.error, true);
    if (groupManageDialog.open) groupManageStatus.textContent = payload.error;
    if (action === "history" && activeGroup === name) appendSystemMessage(payload.error, true);
    return;
  }
  if (action === "list") {
    joinedGroupNames.clear();
    for (const group of payload.groups) {
      joinedGroupNames.add(group.name);
    }
    renderJoinedGroups();
    groupRequests.replaceChildren();
    groupSection(groupRequests, "我的申请", payload.requests, (line, item) => {
      line.textContent = `${item.name} · ${item.status === "pending" ? "待审批" : "未通过"}`;
    });
  } else if (action === "details") {
    if (activeGroup === name && groupManageDialog.open) renderGroupDetails(payload);
  } else if (action === "history") {
    loadedGroupHistory.add(name);
    const ids = new Set((messageNodesByChannel.get(`group:${name}`) || []).map(node => node.dataset.messageId));
    for (const message of payload.messages) {
      if (ids.has(message.msg_id)) continue;
      ids.add(message.msg_id);
      const entry = { ...message, ts: Number(message.ts), group: name, history: true };
      if (message.type === "voice") appendVoiceMessage(entry);
      else if (message.type === "image" || message.type === "file") appendImageMessage(entry);
      else if (message.type === "group_chat") appendChatMessage(entry);
    }
    if (activeGroup === name) renderCurrentChannel();
  } else if ((action === "create" || action === "apply") && payload.role) {
    joinedGroupNames.add(name);
    renderJoinedGroups();
    groupNameInput.value = "";
    setGroupFeedback(action === "create" ? `已创建群 ${name}` : `你已加入 ${name}`);
    switchChannel(name);
  } else if (action === "apply") {
    setGroupFeedback(payload.awaiting_owner ? "申请已保存，历史群正在等待恢复群主。" : "申请已提交，等待群主或管理员审批。");
    requestGroup("list");
  } else {
    groupManageStatus.textContent = ({ approve: "已同意入群", reject: "已拒绝申请", promote: "已设为管理员", demote: "已取消管理员" })[action] || "已更新";
    if (activeGroup === name && groupManageDialog.open) requestGroup("details", name);
  }
}

function resetGroupsAfterDisconnect() {
  groupAccount = false;
  personalContacts = [];
  incomingFriendRequests = [];
  outgoingFriendRequests = [];
  renderFriendRequests();
  friendRequestsDialog.close();
  requestReasonDialog.close();
  unreadDmCounts.clear();
  renderOnlineUsers(personalContacts);
  clearContactSearch();
  joinedGroupNames.clear();
  loadedGroupHistory.clear();
  groupRequests.replaceChildren();
  groupDetails.replaceChildren();
  for (const key of [...messageNodesByChannel.keys()]) {
    if (key.startsWith("group:")) messageNodesByChannel.delete(key);
  }
  activeGroup = null;
  groupManageDialog.close();
  groupManageButton.hidden = true;
  renderJoinedGroups();
  setGroupFeedback("");
  updateChannelUI();
  renderCurrentChannel();
}

function closeStickerPanel() {
  stickerPanel.hidden = true;
  stickerButton.setAttribute("aria-expanded", "false");
  stickerManage.setAttribute("aria-pressed", "false");
}

function renderStickerPanel(stickers) {
  stickerBuiltins.replaceChildren();
  for (const { key, emoji } of stickers) {
    const button = document.createElement("button");
    button.type = "button";
    button.dataset.sticker = key;
    button.title = `发送 ${emoji}`;
    button.setAttribute("aria-label", `发送表情 ${emoji}`);
    button.textContent = emoji;
    button.addEventListener("click", () => sendSticker(key));
    stickerBuiltins.append(button);
  }
}

const CUSTOM_STICKER_LIMIT = 32;
const customStickerUrl = /^\/data\/images\/\d+_\d+\.(png|jpg|jpeg|gif|webp)$/;

function customStickerStorageKey() {
  return `chatroom_custom_stickers:${nickname}`;
}

function readCustomStickers(key = customStickerStorageKey()) {
  try {
    const items = JSON.parse(localStorage.getItem(key) || "[]");
    return Array.isArray(items) ? items.filter(item => typeof item?.name === "string" &&
      typeof item.url === "string" && customStickerUrl.test(item.url)).slice(0, CUSTOM_STICKER_LIMIT) : [];
  } catch {
    return [];
  }
}

function renderCustomStickers() {
  const entries = readCustomStickers();
  const editing = stickerManage.getAttribute("aria-pressed") === "true";
  stickerBuiltins.hidden = Boolean(activeGroup || activeDm);
  stickerManage.hidden = !entries.length;
  stickerManage.textContent = editing ? "完成" : "管理";
  stickerCustom.replaceChildren();
  for (const entry of entries) {
    const button = document.createElement("button");
    button.type = "button";
    button.className = "sticker-thumbnail";
    button.title = `${editing ? "移除" : "发送"} ${entry.name}`;
    button.setAttribute("aria-label", button.title);
    const image = document.createElement("img");
    image.src = entry.url;
    image.alt = "";
    button.append(image);
    if (editing) {
      const remove = document.createElement("span");
      remove.textContent = "×";
      remove.className = "sticker-remove-mark";
      button.append(remove);
    }
    button.addEventListener("click", () => {
      try {
        if (editing) {
          const remaining = readCustomStickers().filter(item => item.url !== entry.url);
          localStorage.setItem(customStickerStorageKey(), JSON.stringify(remaining));
          if (!remaining.length) stickerManage.setAttribute("aria-pressed", "false");
          renderCustomStickers();
          (remaining.length ? stickerManage : stickerAdd).focus();
          stickerStatus.textContent = "已移除收藏";
        } else {
          sendChatImage(entry.url);
          closeStickerPanel();
          messageInput.focus();
        }
      } catch (error) {
        stickerStatus.textContent = error.message;
      }
    });
    stickerCustom.append(button);
  }
  stickerStatus.textContent = entries.length
    ? `本机收藏 ${entries.length}/${CUSTOM_STICKER_LIMIT}`
    : "添加 PNG、JPG、WebP 或 GIF，单张最多 10 MiB。";
}

stickerAdd.addEventListener("click", () => stickerFile.click());
stickerManage.addEventListener("click", () => {
  stickerManage.setAttribute("aria-pressed", String(stickerManage.getAttribute("aria-pressed") !== "true"));
  renderCustomStickers();
});
stickerFile.addEventListener("change", async () => {
  const file = stickerFile.files[0];
  stickerFile.value = "";
  if (!file || stickerAdd.disabled) return;
  const key = customStickerStorageKey();
  stickerAdd.disabled = true;
  try {
    if (readCustomStickers(key).length >= CUSTOM_STICKER_LIMIT) throw new Error("收藏已满，请先移除一张表情");
    if (!["image/png", "image/jpeg", "image/gif", "image/webp"].includes(getMimeTypeForImage(file))) {
      throw new Error("请选择 PNG、JPG、WebP 或 GIF");
    }
    if (file.size > 10 * 1024 * 1024) throw new Error("图片大小不能超过 10 MiB");
    const previewUrl = URL.createObjectURL(file);
    try {
      const preview = new Image();
      preview.src = previewUrl;
      await preview.decode();
    } catch {
      throw new Error("无法读取该图片");
    } finally {
      URL.revokeObjectURL(previewUrl);
    }
    stickerStatus.textContent = "正在上传表情…";
    const url = await uploadChatImage(file);
    if (!customStickerUrl.test(url)) throw new Error("服务器返回了无效的图片地址");
    const entries = readCustomStickers(key);
    if (entries.length >= CUSTOM_STICKER_LIMIT) throw new Error("收藏已满，请先移除一张表情");
    entries.push({ name: file.name.slice(0, 80), url });
    localStorage.setItem(key, JSON.stringify(entries));
    if (key === customStickerStorageKey()) {
      stickerManage.setAttribute("aria-pressed", "false");
      renderCustomStickers();
      stickerStatus.textContent = "已收藏，点击缩略图发送";
    }
  } catch (error) {
    if (key === customStickerStorageKey()) stickerStatus.textContent = error.message;
  } finally {
    stickerAdd.disabled = false;
  }
});

async function loadStickers() {
  let stickers = FALLBACK_STICKERS;
  try {
    const response = await fetch("/api/stickers", {
      method: "GET",
      headers: { Accept: "application/json" },
      cache: "no-store",
    });
    if (!response.ok) throw new Error("sticker request failed");
    const result = await response.json();
    const valid = Array.isArray(result.stickers)
      ? result.stickers.filter(
          ({ key, emoji }) =>
            ALLOWED_STICKER_KEYS.has(key) && typeof emoji === "string" && emoji.trim(),
        )
      : [];
    if (!valid.length) throw new Error("invalid sticker response");
    stickers = valid;
  } catch {}

  stickerMap = new Map(stickers.map(({ key, emoji }) => [key, emoji]));
  renderStickerPanel(stickers);
}

function sendSticker(key) {
  if (
    activeGroup ||
    !stickerMap.has(key) ||
    socket?.readyState !== WebSocket.OPEN ||
    !hasJoined
  ) {
    return;
  }
  const payload = {
    type: "chat",
    text: "",
    sticker: key,
    msg_id: `${Date.now()}_${nickname}`,
  };
  if (activeReplyTo) {
    payload.reply_to = activeReplyTo;
    clearReplyTo();
  }
  socket.send(JSON.stringify(payload));
  closeStickerPanel();
  messageInput.focus();
  playSendSound();
}

function setComposerEnabled(enabled) {
  composerEnabled = enabled;
  messageInput.disabled = !enabled;
  groupNameInput.disabled = !enabled;
  joinGroupButton.disabled = !enabled;
  createGroupButton.disabled = !enabled;
  voiceButton.disabled = !enabled || voiceBusy;
  if (imageButton) imageButton.disabled = !enabled;
  fileButton.disabled = !enabled;

  if (!enabled) cancelVoiceRecording();
  updateChannelUI();
  updateSendButtonState();
}

function updateSendButtonState() {
  sendButton.disabled =
    !composerEnabled ||
    !hasJoined ||
    socket?.readyState !== WebSocket.OPEN ||
    !messageInput.value.trim();
}

function hideConnectionBanner() {
  clearTimeout(connectionBannerTimer);
  connectionBanner.hidden = true;
  retryButton.hidden = true;
  connectionDot.classList.remove("offline");
}

function showConnectionBanner(message, state = "waiting", allowRetry = false) {
  clearTimeout(connectionBannerTimer);
  connectionMessage.textContent = message;
  connectionBanner.hidden = false;
  connectionBanner.classList.toggle("error", state === "error");
  connectionBanner.classList.toggle("restored", state === "restored");
  connectionBanner.querySelector(".banner-spinner").hidden = state !== "waiting";
  retryButton.hidden = !allowRetry;
  connectionDot.classList.toggle("offline", state !== "restored");
}

function completeConnection() {
  clearTimeout(connectionTimer);
  const restored = hasJoined;
  loginPending = false;
  hasJoined = true;
  retryCount = 0;
  setLoginLoading(false);
  if (restored) {
    showConnectionBanner("连接已恢复，可以继续聊天", "restored");
    connectionBannerTimer = setTimeout(hideConnectionBanner, 3000);
  } else {
    hideConnectionBanner();
  }
}

function isCurrentSocket(event) {
  return event.currentTarget === socket;
}

// ==========================================
// 11. WebSocket 连接与消息调度
// ==========================================

function connect(isReconnect = false) {
  clearTimeout(reconnectTimer);
  clearTimeout(connectionTimer);
  intentionalClose = false;
  loginPending = true;

  if (!isReconnect) {
    setLoginLoading(true);
    setLoginError("");
  } else {
    showConnectionBanner("正在重新连接聊天室…");
    setComposerEnabled(false);
  }

  if (!navigator.onLine) {
    handleConnectionLoss("网络已断开");
    return;
  }

  const protocol = location.protocol === "https:" ? "wss:" : "ws:";
  const ws = new WebSocket(`${protocol}//${location.host}/ws`);
  socket = ws;
  connectionTimer = setTimeout(() => {
    if (ws === socket && loginPending) handleConnectionLoss("连接超时");
  }, CONNECTION_TIMEOUT_MS);

  ws.addEventListener("open", (event) => {
    if (!isCurrentSocket(event)) return;
    if (sessionToken && (isReconnect || currentAuthMode === "token")) {
      ws.send(JSON.stringify({ type: "auth_token", token: sessionToken }));
    } else if (currentAuthMode === "register") {
      ws.send(JSON.stringify({ type: "register", username: nickname, password: currentPassword }));
    } else if (currentPassword) {
      ws.send(JSON.stringify({ type: "login", nickname, password: currentPassword }));
    } else {
      ws.send(JSON.stringify({ type: "login", nickname }));
    }
  });

  ws.addEventListener("message", handleMessage);
  ws.addEventListener("close", handleClose);
}

function handleMessage(event) {
  if (!isCurrentSocket(event)) return;

  let payload;
  try {
    payload = JSON.parse(event.data);
  } catch {
    appendSystemMessage("收到了一条无法识别的服务器消息", true);
    return;
  }

  if (!payload || typeof payload.type !== "string") return;

  if (
    historyLoading &&
    hasJoined &&
    ["chat", "mention", "group_chat", "voice", "image", "file", "dm"].includes(payload.type)
  ) {
    pendingRealtimePayloads.push(payload);
    return;
  }

  processPayload(payload);
}

function updateClusterNodeBadge(nodeId, port) {
  const badge = document.querySelector("#cluster-node-badge");
  if (!badge) return;
  if (nodeId) {
    badge.textContent = `🌐 ${nodeId}`;
    badge.title = `当前连接的分布式集群节点: ${nodeId}${port ? ` (端口 ${port})` : ""}\n点击查看节点详情`;
    badge.hidden = false;
    badge.onclick = () => {
      alert(`【分布式集群节点】\n• 当前节点 ID: ${nodeId}\n• 端口: ${port || "默认"}\n• 架构: 分布式网格 (Distributed Mesh)\n\n所有节点间公聊、私聊与撤回均已全网实时打通！`);
    };
  } else {
    badge.hidden = true;
  }
}

function processPayload(payload) {
  if (payload.type === "assistant_result") {
    receiveAssistantResult(payload);
    return;
  }
  if (payload.type === "contact_changed") {
    requestContacts("list");
    return;
  }
  if (payload.type === "contact_result") {
    handleContactResult(payload);
    return;
  }
  if (payload.type === "group_result") {
    handleGroupResult(payload);
    return;
  }
  if (payload.type === "group_changed") {
    if (groupAccount) requestGroup("list");
    if (activeGroup && groupManageDialog.open) requestGroup("details", activeGroup);
    return;
  }
  if (payload.type === "login_success") {
    mediaNodePort = payload.port;
    mediaNodeId = payload.node_id || "";
    groupAccount = payload.group_account === true;
    assistantServerAvailable = payload.assistant_tools === true;
    if (payload.token) {
      sessionToken = payload.token;
      localStorage.setItem("chatroom_token", sessionToken);
    }
    if (payload.nickname) {
      nickname = payload.nickname;
      localStorage.setItem("chatroom_nickname", nickname);
    }
    if (payload.node_id) {
      updateClusterNodeBadge(payload.node_id, payload.port);
    }
    completeConnection();
    historyLoading = !historyLoaded;
    showChatView();
    if (groupAccount) requestGroup("list");
    startStatusPolling();
    if (historyLoading) void loadHistory();
    return;
  }

  if (payload.type === "register_success") {
    mediaNodePort = payload.port;
    mediaNodeId = payload.node_id || "";
    groupAccount = payload.group_account === true;
    assistantServerAvailable = payload.assistant_tools === true;
    if (payload.token) {
      sessionToken = payload.token;
      localStorage.setItem("chatroom_token", sessionToken);
    }
    if (payload.username) {
      nickname = payload.username;
      localStorage.setItem("chatroom_nickname", nickname);
    }
    completeConnection();
    showChatView();
    if (groupAccount) requestGroup("list");
    startStatusPolling();
    appendSystemMessage(`🎉 欢迎新注册用户 ${nickname}！`);
    if (!historyLoaded) void loadHistory();

    if (payload.recovery_key) {
      showRecoveryKeyModal(payload.recovery_key);
    }
    return;
  }

  if (payload.type === "ack") {
    const ackId = payload.msg_id;
    if (ackId) {
      if (pendingAckTimers.has(ackId)) {
        clearTimeout(pendingAckTimers.get(ackId));
        pendingAckTimers.delete(ackId);
      }
      const el = document.querySelector(`.msg-ack-status[data-ack-id="${CSS.escape(ackId)}"]`);
      if (el) {
        if (payload.status === "offline_queued") {
          el.className = "msg-ack-status delivered ack-offline-queued";
          el.textContent = "📬";
          el.title = payload.info || "对方当前离线，已保存为离线留言";
        } else {
          el.className = "msg-ack-status delivered";
          el.textContent = "✔️";
          el.title = "已送达";
        }
      }
    }
    return;
  }

  if (payload.type === "unread_sync") {
    if (payload.counts && typeof payload.counts === "object") {
      for (const [sender, count] of Object.entries(payload.counts)) {
        unreadDmCounts.set(sender, Number(count));
      }
    }
    if (Array.isArray(payload.messages)) {
      for (const msg of payload.messages) {
        if (msg && msg.from) {
          const chKey = `dm:${msg.from}`;
          if (!messageNodesByChannel.has(chKey)) messageNodesByChannel.set(chKey, []);
          if (msg.type === "voice") {
            appendVoiceMessage({ ...msg, ts: Number(msg.ts), dm: msg.from });
          } else if (msg.type === "file" || msg.type === "image") {
            appendImageMessage({ ...msg, ts: Number(msg.ts), dm: msg.from });
          } else if (msg.type === "dm") {
            appendChatMessage({ ...msg, ts: Number(msg.ts), dm: msg.from });
          }
        }
      }
    }
    renderOnlineUsers(personalContacts);
    if (payload.total > 0) {
      playReceiveSound();
      appendSystemMessage(`📬 您有 ${payload.total} 条未读离线留言`);
    }
    return;
  }

  if (payload.type === "dm_history") {
    const peer = typeof payload.peer === "string" ? payload.peer : "";
    if (!hasJoined || !peer || !Array.isArray(payload.messages)) return;
    const ids = new Set((messageNodesByChannel.get("dm:" + peer) || []).map(node => node.dataset.messageId));
    for (const message of payload.messages) {
      if (!message || ids.has(message.msg_id)) continue;
      const entry = { ...message, ts: Number(message.ts), dm: peer, history: true };
      if (message.type === "voice") appendVoiceMessage(entry);
      else if (message.type === "image" || message.type === "file") appendImageMessage(entry);
      else if (message.type === "dm") appendChatMessage(entry);
      if (message.msg_id) ids.add(message.msg_id);
    }
    if (activeDm === peer) renderCurrentChannel();
    return;
  }

  if (payload.type === "mark_read_ack") {
    if (payload.from) {
      unreadDmCounts.delete(payload.from);
      renderOnlineUsers(personalContacts);
    }
    return;
  }

  if (payload.type === "error") {
    const errorMsg = typeof payload.msg === "string" ? payload.msg : "系统提示错误";
    if (loginPending) {
      if (hasJoined && (errorMsg === "该账号当前已在线" || errorMsg.startsWith("该账号已在其他集群节点登录"))) {
        handleConnectionLoss(errorMsg);
        return;
      }
      if (errorMsg.includes("凭据") || errorMsg.includes("过期") || errorMsg.includes("密码")) {
        if (sessionToken && (hasJoined || currentAuthMode === "token")) {
          setAuthMode(sessionToken.startsWith("account_") ? "login" : "guest");
          nicknameInput.value = nickname;
          if (passwordInput) passwordInput.value = "";
        }
        localStorage.removeItem("chatroom_token");
        sessionToken = "";
      }
      intentionalClose = true;
      socket?.close();
      showLoginView(errorMsg);
      return;
    }
    appendSystemMessage(`⚠️ ${errorMsg}`);
    if (errorMsg.includes("移出") || errorMsg.includes("管理员")) {
      intentionalClose = true;
      socket?.close();
      showLoginView(errorMsg);
      alert(errorMsg);
    }
    return;
  }

  if (payload.type === "system") {
    const message = typeof payload.msg === "string" ? payload.msg : "系统通知";
    if (message.startsWith("📢 [系统公告] ")) {
      appendSystemMessage(message, false, null, "global");
      return;
    }
    const isOwnLogin = loginPending && message === `${nickname} 上线了`;

    if (isOwnLogin) {
      completeConnection();
      historyLoading = !historyLoaded;
      showChatView();
      startStatusPolling();
      if (historyLoading) void loadHistory();
    }

    appendSystemMessage(message);
    void fetchStatus();
    return;
  }

  if (payload.type === "chat") {
    if (!hasJoined) return;
    const from = typeof payload.from === "string" ? payload.from : "匿名用户";
    const text = typeof payload.text === "string" ? payload.text : "";
    const sticker = typeof payload.sticker === "string" ? payload.sticker : "";
    const ts = Number(payload.ts);
    const msg_id = payload.msg_id || `${ts}_${from}`;
    const reply_to = payload.reply_to;
    const messageKey = `${from}\u0000${text}\u0000${sticker}\u0000${ts}`;
    if (historyMessageKeys.delete(messageKey)) return;

    appendChatMessage({
      from,
      text,
      ts,
      sticker,
      msg_id,
      reply_to,
    });
    if (from !== nickname) {
      playReceiveSound();
      sendDesktopNotification(from, text || (sticker ? `[表情]` : "发来消息"));
    }
    return;
  }

  if (payload.type === "image" || payload.type === "file") {
    if (!hasJoined || typeof payload.url !== "string" || !payload.url) return;
    const from = typeof payload.from === "string" ? payload.from : "匿名用户";
    const group = payload.group || null;
    const dm = payload.to ? (from === nickname ? payload.to : from) : null;
    const msg_id = payload.msg_id || `${payload.ts}_${from}`;
    appendImageMessage({
      from,
      url: payload.url,
      name: payload.type === "file" ? payload.name : null,
      size: payload.size,
      ts: Number(payload.ts),
      msg_id,
      reply_to: payload.reply_to,
      group,
      dm,
    });
    if (from !== nickname) {
      playReceiveSound();
      sendDesktopNotification(from, payload.type === "file" ? "[文件]" : "[图片]");
    }
    return;
  }

  if (payload.type === "reaction") {
    const { from, msg_id, emoji } = payload;
    if (!msg_id || !emoji) return;

    if (!messageReactions.has(msg_id)) {
      messageReactions.set(msg_id, new Map());
    }
    const msgMap = messageReactions.get(msg_id);
    if (!msgMap.has(emoji)) {
      msgMap.set(emoji, new Set());
    }
    const userSet = msgMap.get(emoji);
    if (userSet.has(from)) {
      userSet.delete(from);
      if (userSet.size === 0) msgMap.delete(emoji);
    } else {
      userSet.add(from);
    }

    renderReactionBadges(msg_id);
    return;
  }

  if (payload.type === "recall") {
    const { msg_id, from } = payload;
    if (msg_id) {
      handleMessageRecall(msg_id, from || "某人");
    }
    return;
  }

  if (payload.type === "typing") {
    if (!hasJoined || payload.from === nickname) return;
    showTypingIndicator(payload.from);
    return;
  }

  if (payload.type === "mention") {
    if (!hasJoined) return;
    const from = typeof payload.from === "string" ? payload.from : "匿名用户";
    const text = typeof payload.text === "string" ? payload.text : "";
    highlightMention({ from, text, ts: Number(payload.ts) });
    playMentionTone();
    startMentionTitleAlert();
    sendDesktopNotification(`🔔 ${from} @了你`, text);
    return;
  }

  if (payload.type === "dm") {
    if (!hasJoined) return;
    const from = typeof payload.from === "string" ? payload.from : "";
    const to = typeof payload.to === "string" ? payload.to : "";
    const peer = from === nickname ? to : from;
    if (!from || !to || !peer || peer === nickname) return;

    appendChatMessage({
      from,
      text: typeof payload.text === "string" ? payload.text : "",
      ts: Number(payload.ts),
      msg_id: payload.msg_id,
      reply_to: payload.reply_to,
      dm: peer,
    });
    if (from !== nickname) {
      playReceiveSound();
      sendDesktopNotification(`🔒 私聊 · ${from}`, typeof payload.text === "string" ? payload.text : "[私聊消息]");
      if (activeDm !== peer) {
        const prev = unreadDmCounts.get(peer) || 0;
        unreadDmCounts.set(peer, prev + 1);
        renderOnlineUsers(personalContacts);
        appendSystemMessage(`🔒 来自 ${peer} 的私聊消息，点击查看`, false, () => switchDm(peer));
      } else {
        if (socket && socket.readyState === WebSocket.OPEN) {
          socket.send(JSON.stringify({ type: "mark_read", from: peer }));
        }
      }
    }
    return;
  }

  if (payload.type === "group_chat") {
    if (!hasJoined || typeof payload.group !== "string" || !payload.group.trim()) return;
    const group = payload.group.trim();
    if (!joinedGroupNames.has(group)) {
      joinedGroupNames.add(group);
      renderJoinedGroups();
    }
    const from = typeof payload.from === "string" ? payload.from : "匿名用户";
    appendChatMessage({
      from,
      text: typeof payload.text === "string" ? payload.text : "",
      ts: Number(payload.ts),
      msg_id: payload.msg_id,
      reply_to: payload.reply_to,
      group,
    });
    if (from !== nickname) {
      playReceiveSound();
      sendDesktopNotification(`群 [${group}] · ${from}`, typeof payload.text === "string" ? payload.text : "[群消息]");
      if (activeGroup !== group) {
        appendSystemMessage(`群 ${group} 有新消息，点击查看`, false, () => switchChannel(group));
      }
    }
    return;
  }

  if (payload.type === "voice") {
    if (!hasJoined || typeof payload.url !== "string" || !payload.url) return;
    const dm = payload.to ? (payload.from === nickname ? payload.to : payload.from) : null;
    appendVoiceMessage({
      from: typeof payload.from === "string" ? payload.from : "匿名用户",
      url: payload.url,
      ts: Number(payload.ts),
      group: payload.group || null,
      dm,
      msg_id: payload.msg_id,
    });
    if (payload.from !== nickname) {
      playReceiveSound();
      if (dm && activeDm !== dm) {
        unreadDmCounts.set(dm, (unreadDmCounts.get(dm) || 0) + 1);
        renderOnlineUsers(personalContacts);
      }
      if (dm && activeDm === dm && socket?.readyState === WebSocket.OPEN) {
        socket.send(JSON.stringify({ type: "mark_read", from: dm }));
      }
    }
    return;
  }
}

function handleClose(event) {
  if (!isCurrentSocket(event)) return;
  const reason = event.code === 1000 ? "服务器已关闭连接" : "与服务器的连接意外中断";
  handleConnectionLoss(reason);
}

function handleConnectionLoss(reason) {
  clearTimeout(connectionTimer);
  const disconnectedSocket = socket;
  socket = null;
  disconnectedSocket?.close();

  if (intentionalClose) {
    intentionalClose = false;
    return;
  }

  loginPending = false;
  if (!hasJoined) {
    setLoginLoading(false);
    setLoginError(navigator.onLine
      ? `${reason}，请确认服务器可用后重试`
      : "网络已断开，请恢复网络后重试");
    return;
  }

  interruptAssistant();
  stopStatusPolling();
  onlineCount.textContent = "连接中断";
  if (composerEnabled) resetGroupsAfterDisconnect();
  scheduleReconnect(reason);
}

function scheduleReconnect(reason) {
  clearTimeout(reconnectTimer);
  setComposerEnabled(false);

  if (!navigator.onLine) {
    showConnectionBanner("网络已断开，恢复后将自动重连", "error");
    return;
  }

  if (retryCount >= MAX_RETRIES) {
    showConnectionBanner(`${reason}。自动重连失败，请检查网络或服务器后重试`, "error", true);
    return;
  }

  const delay = Math.min(1000 * 2 ** retryCount, 16_000);
  retryCount += 1;
  showConnectionBanner(`${reason}，${Math.round(delay / 1000)} 秒后重连…`);
  reconnectTimer = setTimeout(() => connect(true), delay);
}

// ==========================================
// 12. 消息节点构建与渲染
// ==========================================

function appendChatMessage({ from, text, ts, sticker = "", group = null, dm = null, msg_id = null, reply_to = null, history = false }) {
  const emoji = stickerMap.get(sticker) || "";
  if (!text && !emoji) return;
  const effectiveId = msg_id || `${ts}_${from}`;
  const row = document.createElement("article");
  const mine = from === nickname;
  row.className = `message-row${mine ? " mine" : ""}${group ? " group-message" : ""}${dm ? " dm-message" : ""}`;
  row.dataset.messageFrom = from;
  row.dataset.messageText = text;
  row.dataset.messageId = effectiveId;
  row.id = `msg-${effectiveId}`;
  if (Number.isFinite(ts)) row.dataset.messageTs = String(ts);

  const meta = document.createElement("div");
  meta.className = "message-meta";

  // 头像
  const avatar = createAvatarElement(from, "sm");
  meta.append(avatar);

  const author = document.createElement("span");
  author.className = "message-author";
  author.textContent = mine ? "我" : from;

  const time = document.createElement("time");
  setMessageTime(time, ts);

  const bubble = document.createElement("div");
  bubble.className = "message-bubble";
  bubble.classList.toggle("sticker-only", !text && Boolean(emoji));

  // 引用回复
  if (reply_to) {
    renderQuoteBubble(reply_to, bubble);
  }

  if (text) {
    const textNode = document.createElement("div");
    textNode.className = "message-text";
    renderMarkdownContent(text, textNode);
    bubble.append(textNode);
  }

  if (emoji) {
    const stickerNode = document.createElement("span");
    stickerNode.className = text ? "message-sticker inline" : "message-sticker large";
    stickerNode.setAttribute("aria-label", `表情 ${emoji}`);
    stickerNode.textContent = emoji;
    bubble.append(stickerNode);
  }

  if (group) {
    const groupBadge = document.createElement("span");
    groupBadge.className = "group-message-badge";
    groupBadge.textContent = `群 ${group}`;
    meta.prepend(groupBadge);
  }

  if (dm) {
    const dmBadge = document.createElement("span");
    dmBadge.className = "dm-message-badge";
    dmBadge.textContent = "🔒 私聊";
    meta.prepend(dmBadge);
  }

  meta.append(author, time);

  if (mine) {
    const ackStatus = document.createElement("span");
    ackStatus.className = `msg-ack-status ${history ? "delivered" : "pending"}`;
    ackStatus.dataset.ackId = effectiveId;
    ackStatus.textContent = history ? "✔️" : "⏳";
    ackStatus.title = history ? "已送达" : "发送中";
    meta.append(ackStatus);

    if (!history) {
      const timer = setTimeout(() => {
        if (ackStatus.classList.contains("pending")) {
          ackStatus.className = "msg-ack-status failed";
          ackStatus.textContent = "⚠️";
          ackStatus.title = "发送未确认，点击重试";
        }
      }, 5000);
      pendingAckTimers.set(effectiveId, timer);
    }
  }

  // 快捷反应浮层
  const reactionBar = createReactionBar(effectiveId, from, text || emoji);
  row.append(reactionBar);

  // 聚合反应徽章容器
  const badgesContainer = document.createElement("div");
  badgesContainer.className = "reaction-badges";
  badgesContainer.id = `reactions-${effectiveId}`;

  row.append(meta, bubble, badgesContainer);

  const channelKey = dm ? `dm:${dm}` : group ? `group:${group}` : "global";
  if (history) {
    const channelNodes = messageNodesByChannel.get(channelKey) || [];
    channelNodes.unshift(row);
    messageNodesByChannel.set(channelKey, channelNodes);
    return;
  }
  enqueueMessageNode(row, channelKey);
}

function appendImageMessage({ from, url, ts, name = null, size = 0, msg_id = null, reply_to = null, group = null, dm = null, history = false }) {
  const effectiveId = msg_id || `${ts}_${from}`;
  const row = document.createElement("article");
  const mine = from === nickname;
  row.className = `message-row${mine ? " mine" : ""}${group ? " group-message" : ""}${dm ? " dm-message" : ""}`;
  row.dataset.messageFrom = from;
  row.dataset.messageId = effectiveId;
  row.id = `msg-${effectiveId}`;
  if (Number.isFinite(ts)) row.dataset.messageTs = String(ts);

  const meta = document.createElement("div");
  meta.className = "message-meta";

  const avatar = createAvatarElement(from, "sm");
  meta.append(avatar);

  const author = document.createElement("span");
  author.className = "message-author";
  author.textContent = mine ? "我" : from;

  const time = document.createElement("time");
  setMessageTime(time, ts);

  const bubble = document.createElement("div");
  bubble.className = "message-bubble";

  if (reply_to) {
    renderQuoteBubble(reply_to, bubble);
  }

  if (name) {
    if (!/^\/api\/files\/[a-f0-9]{32}$/.test(url)) return;
    const key = dm ? `dm:${dm}` : group ? `group:${group}` : "global";
    if (messageNodesByChannel.get(key)?.some(node => node.dataset.messageId === effectiveId)) return;
    const download = document.createElement("a");
    download.className = "file-download";
    download.href = url;
    download.download = name;
    download.textContent = `📎 ${name} · ${size < 1024 ? size + " B" : (size / 1024).toFixed(1) + " KiB"} · 下载`;
    bubble.append(download);
  } else {
    const imgWrap = document.createElement("div");
    imgWrap.className = "message-image-wrap";
    const img = document.createElement("img");
    img.className = "message-image";
    img.src = url;
    img.alt = "图片消息";
    img.loading = "lazy";
    img.addEventListener("click", () => openLightbox(url));
    imgWrap.append(img);
    bubble.append(imgWrap);
  }

  if (group) {
    const groupBadge = document.createElement("span");
    groupBadge.className = "group-message-badge";
    groupBadge.textContent = `群 ${group}`;
    meta.prepend(groupBadge);
  }

  if (dm) {
    const dmBadge = document.createElement("span");
    dmBadge.className = "dm-message-badge";
    dmBadge.textContent = "🔒 私聊";
    meta.prepend(dmBadge);
  }

  meta.append(author, time);

  const reactionBar = createReactionBar(effectiveId, from, name ? "[文件]" : "[图片]");
  row.append(reactionBar);

  const badgesContainer = document.createElement("div");
  badgesContainer.className = "reaction-badges";
  badgesContainer.id = `reactions-${effectiveId}`;

  row.append(meta, bubble, badgesContainer);

  const channelKey = dm ? `dm:${dm}` : group ? `group:${group}` : "global";
  if (history) {
    const channelNodes = messageNodesByChannel.get(channelKey) || [];
    channelNodes.unshift(row);
    messageNodesByChannel.set(channelKey, channelNodes);
    return;
  }
  enqueueMessageNode(row, channelKey);
}

function appendVoiceMessage({ from, url, ts, group = null, dm = null, msg_id = null, history = false }) {
  const effectiveId = msg_id || `${ts}_${from}`;
  const channelKey = dm ? "dm:" + dm : group ? "group:" + group : "global";
  if (messageNodesByChannel.get(channelKey)?.some(node => node.dataset.messageId === effectiveId)) return;
  const row = document.createElement("article");
  const mine = from === nickname;
  row.className = `message-row voice-message${mine ? " mine" : ""}${group ? " group-message" : ""}${dm ? " dm-message" : ""}`;
  row.dataset.messageId = effectiveId;
  row.id = `msg-${effectiveId}`;

  const meta = document.createElement("div");
  meta.className = "message-meta";

  const avatar = createAvatarElement(from, "sm");
  meta.append(avatar);

  const author = document.createElement("span");
  author.className = "message-author";
  author.textContent = mine ? "我" : from;

  const time = document.createElement("time");
  setMessageTime(time, ts);

  const bubble = document.createElement("div");
  bubble.className = "message-bubble voice-bubble";

  const audio = document.createElement("audio");
  audio.controls = true;
  audio.preload = "none";
  audio.setAttribute("aria-label", `${author.textContent}发送的语音消息`);
  if (dm && /^\/api\/voice\/[a-f0-9]{32}$/.test(url)) {
    const play = document.createElement("button");
    play.className = "voice-button";
    play.type = "button";
    play.textContent = "▶ 播放语音";
    audio.hidden = true;
    play.addEventListener("click", async () => {
      play.disabled = true;
      try {
        const response = await fetch(mediaRoute(url), {
          headers: { Authorization: "Bearer " + sessionToken },
          cache: "no-store",
        });
        if (!response.ok) throw new Error("无法读取语音");
        audio.src = URL.createObjectURL(await response.blob());
        play.hidden = true;
        audio.hidden = false;
        await audio.play().catch(() => {});
      } catch {
        showVoiceFeedback("语音加载失败，请稍后再试", true);
      } finally {
        play.disabled = false;
      }
    });
    bubble.append(play);
  } else {
    audio.src = url;
  }

  const duration = document.createElement("span");
  duration.className = "voice-duration";
  duration.textContent = "--:--";

  audio.addEventListener("loadedmetadata", () => {
    duration.textContent = formatDuration(audio.duration);
  });
  audio.addEventListener("error", () => {
    duration.textContent = "无法播放";
  });

  if (group) {
    const groupBadge = document.createElement("span");
    groupBadge.className = "group-message-badge";
    groupBadge.textContent = `群 ${group}`;
    meta.prepend(groupBadge);
  }

  meta.append(author, time);
  bubble.append(audio, duration);

  const reactionBar = createReactionBar(effectiveId, from, "[语音]");
  row.append(reactionBar);

  const badgesContainer = document.createElement("div");
  badgesContainer.className = "reaction-badges";
  badgesContainer.id = `reactions-${effectiveId}`;

  row.append(meta, bubble, badgesContainer);
  if (history) {
    const nodes = messageNodesByChannel.get(channelKey) || [];
    nodes.unshift(row);
    messageNodesByChannel.set(channelKey, nodes);
  } else {
    enqueueMessageNode(row, channelKey);
  }
}

function formatDuration(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return "--:--";
  const totalSeconds = Math.floor(seconds);
  const minutes = Math.floor(totalSeconds / 60);
  const remainingSeconds = totalSeconds % 60;
  return `${String(minutes).padStart(2, "0")}:${String(remainingSeconds).padStart(2, "0")}`;
}

function appendSystemMessage(message, isError = false, onClick = null, channelKey = getChannelKey()) {
  if (chatView.hidden) return;

  const item = document.createElement("div");
  item.className = `system-message${isError ? " error" : ""}${onClick ? " actionable" : ""}`;
  const content = document.createElement(onClick ? "button" : "span");
  if (onClick) {
    content.type = "button";
    content.addEventListener("click", onClick);
  }
  content.textContent = message;
  item.append(content);
  enqueueMessageNode(item, channelKey);
}

function enqueueMessageNode(node, channelKey = getChannelKey()) {
  const channelNodes = messageNodesByChannel.get(channelKey) || [];
  channelNodes.push(node);
  messageNodesByChannel.set(channelKey, channelNodes);
  if (channelKey !== getChannelKey()) return;

  pendingMessageNodes.push({ node, channelKey });
  if (renderFrame !== null) return;
  renderFrame = requestAnimationFrame(flushMessageQueue);
}

function flushMessageQueue() {
  renderFrame = null;
  if (!pendingMessageNodes.length) return;

  const nearBottom = messages.scrollHeight - messages.scrollTop - messages.clientHeight < 96;
  const fragment = document.createDocumentFragment();
  for (const { node, channelKey } of pendingMessageNodes.splice(0)) {
    if (channelKey === getChannelKey()) fragment.append(node);
  }
  messages.querySelector(".empty-state")?.remove();
  messages.append(fragment);

  if (nearBottom) messages.scrollTo({ top: messages.scrollHeight, behavior: "smooth" });
}

function highlightMention({ from, text, ts }) {
  const rows = messages.querySelectorAll(".message-row:not(.mine)");
  for (let index = rows.length - 1; index >= 0; index -= 1) {
    const row = rows[index];
    if (
      row.dataset.messageFrom === from &&
      row.dataset.messageText === text &&
      (!row.dataset.messageTs || row.dataset.messageTs === String(ts))
    ) {
      row.classList.add("mention-highlight");
      return;
    }
  }
}

function resizeMessageInput() {
  messageInput.style.height = "auto";
  const nextHeight = Math.min(messageInput.scrollHeight, MAX_TEXTAREA_HEIGHT);
  messageInput.style.height = `${nextHeight}px`;
  messageInput.style.overflowY = messageInput.scrollHeight > MAX_TEXTAREA_HEIGHT ? "auto" : "hidden";
}

function updateViewportHeight() {
  cancelAnimationFrame(viewportFrame);
  viewportFrame = requestAnimationFrame(() => {
    const height = window.visualViewport?.height || window.innerHeight;
    document.documentElement.style.setProperty("--viewport-height", `${Math.round(height)}px`);
  });
}

// ==========================================
// 13. API 历史与状态请求
// ==========================================

async function loadHistory() {
  try {
    const response = await fetch(`/api/history?limit=${HISTORY_LIMIT}`, {
      method: "GET",
      headers: { Accept: "application/json" },
      cache: "no-store",
    });
    if (!response.ok) throw new Error("history request failed");

    const history = await response.json();
    if (!Array.isArray(history)) throw new Error("invalid history response");
    for (let index = history.length - 1; index >= 0; index -= 1) {
      const item = history[index];
      if (item?.type === "file" && !item.group && !item.to) {
        appendImageMessage({ ...item, ts: Number(item.ts), history: true });
        continue;
      }
      if (!item || item.type !== "chat" || item.group) continue;
      const from = typeof item.from === "string" ? item.from : "匿名用户";
      const text = typeof item.text === "string" ? item.text : "";
      const sticker = typeof item.sticker === "string" ? item.sticker : "";
      const ts = Number(item.ts);
      const msg_id = item.msg_id || `${ts}_${from}`;
      historyMessageKeys.add(`${from}\u0000${text}\u0000${sticker}\u0000${ts}`);
      appendChatMessage({
        from,
        text,
        ts,
        sticker,
        msg_id,
        reply_to: item.reply_to,
        history: true,
      });
    }
  } catch {
    appendSystemMessage("历史消息加载失败，实时聊天不受影响", true);
  } finally {
    historyLoading = false;
    historyLoaded = true;
    renderCurrentChannel();
    for (const payload of pendingRealtimePayloads.splice(0)) processPayload(payload);
  }
}

function renderOnlineUsers(users) {
  userListContainer.replaceChildren();
  const sortedUsers = [...users].sort((left, right) => {
    const leftOnline = left.online !== false;
    const rightOnline = right.online !== false;
    if (leftOnline !== rightOnline) return leftOnline ? -1 : 1;
    const lName = left.nickname || left.username || "";
    const rName = right.nickname || right.username || "";
    return lName.localeCompare(rName, "zh-CN");
  });

  for (const user of sortedUsers) {
    const userNick = user.nickname || user.username || "";
    if (!userNick) continue;
    const isOnline = user.online !== false;
    const button = document.createElement("button");
    const isSelf = userNick === nickname;
    button.type = "button";
    button.className = "user-item";
    button.dataset.user = userNick;
    button.classList.toggle("active", userNick === activeDm);
    button.disabled = isSelf;
    button.title = isSelf
      ? `${userNick}（我）`
      : `与 ${userNick} 私聊${isOnline ? (user.address ? ` · ${user.address}` : " · 在线") : " · 离线留言"}`;

    const avatar = createAvatarElement(userNick, "sm");
    const dot = document.createElement("span");
    dot.className = `user-status-dot ${isOnline ? "online" : "offline"}`;
    dot.setAttribute("aria-hidden", "true");
    const name = document.createElement("span");
    name.className = "user-item-name";
    name.textContent = isSelf ? `${userNick}（我）` : userNick;
    button.append(avatar, dot, name);

    const unreadCount = unreadDmCounts.get(userNick) || 0;
    if (unreadCount > 0) {
      const badge = document.createElement("span");
      badge.className = "unread-badge";
      badge.textContent = unreadCount > 99 ? "99+" : String(unreadCount);
      button.append(badge);
    }

    if (!isSelf) button.addEventListener("click", () => switchDm(userNick));
    const row = document.createElement("div");
    row.className = "friend-row";
    row.append(button);
    if (!isSelf) {
      const remove = document.createElement("button");
      remove.className = "friend-remove";
      remove.type = "button";
      remove.title = `删除好友 ${userNick}`;
      remove.setAttribute("aria-label", remove.title);
      remove.textContent = "×";
      remove.addEventListener("click", () => {
        if (window.confirm(`从你的好友列表删除 ${userNick}？`)) requestContacts("remove", userNick);
      });
      row.append(remove);
    }
    userListContainer.append(row);
  }

  if (!sortedUsers.length) {
    const empty = document.createElement("span");
    empty.className = "user-list-empty";
    empty.textContent = groupAccount ? "暂无好友，可在搜索中添加" : "登录账号后使用好友列表";
    userListContainer.append(empty);
  }
}

function requestContacts(action, value = "", id = 0, reason = "") {
  if (!groupAccount || !hasJoined || socket?.readyState !== WebSocket.OPEN) return;
  socket.send(JSON.stringify({ type: "contact_command", action, value, id, reason }));
}

async function fetchStatus() {
  const connection = socket;
  if (!hasJoined || connection?.readyState !== WebSocket.OPEN || loginPending) return;

  try {
    const response = await fetch("/api/status", {
      method: "GET",
      headers: { Accept: "application/json" },
      cache: "no-store",
    });
    if (!response.ok) throw new Error("status request failed");

    const status = await response.json();
    if (socket !== connection) return;
    const count = Number(status.online_count);
    onlineCount.textContent = Number.isFinite(count) ? `${count} 人在线` : "已连接";
  } catch {
    if (socket === connection) onlineCount.textContent = "已连接";
  }
}

function startStatusPolling() {
  stopStatusPolling();
  void fetchStatus();
  renderOnlineUsers(personalContacts);
  requestContacts("list");
  statusTimer = setInterval(() => {
    void fetchStatus();
    requestContacts("list");
  }, STATUS_INTERVAL_MS);
}

function stopStatusPolling() {
  clearInterval(statusTimer);
  statusTimer = null;
}

function sendCurrentMessage() {
  const rawText = messageInput.value;
  const text = rawText.trim();
  if (!text || socket?.readyState !== WebSocket.OPEN || !hasJoined) return;

  // 检查是否为 Slash 指令
  if (text.startsWith("/")) {
    if (executeSlashCommand(text)) {
      messageInput.value = "";
      resizeMessageInput();
      updateSendButtonState();
      return;
    }
  }

  sendRawChatMessage(text);
  messageInput.value = "";
  resizeMessageInput();
  updateSendButtonState();
  messageInput.focus();
}

function showVoiceFeedback(message, isError = false) {
  clearTimeout(voiceFeedbackTimer);
  voiceFeedback.textContent = message;
  voiceFeedback.classList.toggle("error", isError);
  voiceFeedback.hidden = false;
  voiceFeedbackTimer = setTimeout(() => {
    voiceFeedback.hidden = true;
  }, isError ? 5_000 : 3_000);
}

function setVoiceBusy(busy, label = "🎤 语音") {
  voiceBusy = busy;
  voiceButton.disabled = !composerEnabled || busy;
  voiceButton.textContent = label;
}

function setVoiceButtonIdle() {
  voiceButton.classList.remove("recording");
  voiceButton.setAttribute("aria-pressed", "false");
  voiceButton.setAttribute("aria-label", "开始录音");
  setVoiceBusy(false);
}

function getRecordingMimeType() {
  const candidates = [
    "audio/webm;codecs=opus",
    "audio/webm",
    "audio/ogg;codecs=opus",
    "audio/ogg",
  ];
  return candidates.find((type) => MediaRecorder.isTypeSupported(type)) || "";
}

function explainMicrophoneError(error) {
  if (!error) return "无法开启麦克风，请检查录音权限";
  if (error.name === "NotAllowedError" || error.name === "PermissionDeniedError") {
    return "麦克风权限被拒绝，请在浏览器地址栏允许麦克风权限后重试";
  }
  if (error.name === "NotFoundError" || error.name === "DevicesNotFoundError") {
    return "未找到可用麦克风设备，请连接麦克风后重试";
  }
  return `无法录音：${error.message || error.name || "未知错误"}`;
}

async function startVoiceRecording() {
  if (voiceBusy || !composerEnabled || recordingSession) return;
  if (!navigator.mediaDevices?.getUserMedia || typeof MediaRecorder === "undefined") {
    showVoiceFeedback("当前网页可选择音频文件，网页内录音需使用 HTTPS 或本机地址");
    voiceFileInput.click();
    return;
  }

  const mimeType = getRecordingMimeType();
  if (!mimeType) {
    showVoiceFeedback("当前浏览器不支持录制 WebM 或 Ogg 音频", true);
    return;
  }

  setVoiceBusy(true, "正在开启麦克风…");
  const requestId = ++voiceRequestId;
  const channel = getChannelKey();
  const group = activeGroup;
  const to = activeDm;
  const connection = socket;

  let stream;
  try {
    stream = await navigator.mediaDevices.getUserMedia({
      audio: { echoCancellation: true, noiseSuppression: true },
    });
  } catch (error) {
    setVoiceButtonIdle();
    showVoiceFeedback(explainMicrophoneError(error), true);
    return;
  }

  if (requestId !== voiceRequestId || !composerEnabled || channel !== getChannelKey() || connection !== socket) {
    stream.getTracks().forEach((track) => track.stop());
    setVoiceButtonIdle();
    return;
  }

  let recorder;
  try {
    recorder = new MediaRecorder(stream, { mimeType });
  } catch (error) {
    stream.getTracks().forEach((track) => track.stop());
    setVoiceButtonIdle();
    showVoiceFeedback(explainMicrophoneError(error), true);
    return;
  }

  const session = {
    recorder,
    stream,
    channel,
    group,
    to,
    connection,
    chunks: [],
    mimeType: recorder.mimeType || mimeType,
    startedAt: performance.now(),
    timer: null,
    discard: false,
  };
  recordingSession = session;

  recorder.addEventListener("dataavailable", (event) => {
    if (event.data.size > 0) session.chunks.push(event.data);
  });
  recorder.addEventListener(
    "stop",
    () => {
      void finishVoiceRecording(session);
    },
    { once: true },
  );
  recorder.addEventListener(
    "error",
    () => {
      session.discard = true;
      showVoiceFeedback("录音过程中发生错误，请重试", true);
      if (recordingSession === session && recorder.state === "recording") {
        stopVoiceRecording(true);
      }
    },
    { once: true },
  );

  recorder.start(250);
  voiceButton.classList.add("recording");
  voiceButton.setAttribute("aria-pressed", "true");
  voiceButton.setAttribute("aria-label", "停止录音");
  setVoiceBusy(false);
  updateRecordingCountdown(session);
  session.timer = setInterval(() => updateRecordingCountdown(session), 250);
}

function updateRecordingCountdown(session) {
  if (recordingSession !== session || session.recorder.state !== "recording") return;
  const remainingMs = Math.max(0, MAX_RECORDING_MS - (performance.now() - session.startedAt));
  const remainingSeconds = Math.ceil(remainingMs / 1000);
  voiceButton.textContent = `录音中… ${formatDuration(remainingSeconds)}`;
  if (remainingMs <= 0) stopVoiceRecording();
}

function stopVoiceRecording(discard = false) {
  const session = recordingSession;
  if (!session) return;
  session.discard ||= discard;
  clearInterval(session.timer);
  voiceButton.classList.remove("recording");
  voiceButton.setAttribute("aria-pressed", "false");
  setVoiceBusy(true, discard ? "正在取消…" : "正在处理…");
  if (session.recorder.state !== "inactive") session.recorder.stop();
}

function cancelVoiceRecording() {
  voiceRequestId += 1;
  if (recordingSession) {
    stopVoiceRecording(true);
  } else {
    setVoiceButtonIdle();
  }
}

async function finishVoiceRecording(session) {
  clearInterval(session.timer);
  session.stream.getTracks().forEach((track) => track.stop());
  if (recordingSession === session) recordingSession = null;

  const elapsedMs = performance.now() - session.startedAt;
  if (session.discard) {
    setVoiceButtonIdle();
    return;
  }
  if (elapsedMs < MIN_RECORDING_MS) {
    setVoiceButtonIdle();
    showVoiceFeedback("录音太短，请至少录制 0.5 秒", true);
    return;
  }

  const audioBlob = new Blob(session.chunks, { type: session.mimeType });
  if (!audioBlob.size) {
    setVoiceButtonIdle();
    showVoiceFeedback("没有录到声音数据，请重试", true);
    return;
  }

  await sendVoiceAudio(audioBlob, session, session.mimeType.split(";", 1)[0]);
}

async function sendVoiceAudio(audioBlob, session, contentType) {
  if (audioBlob.size > 5 * 1024 * 1024) {
    setVoiceButtonIdle();
    showVoiceFeedback("语音文件不能超过 5 MiB", true);
    return;
  }
  setVoiceBusy(true, "正在上传…");
  try {
    const payload = { type: "voice_send" };
    if (session.to) {
      payload.file_id = await uploadAttachment(audioBlob, { kind: "voice", to: session.to }, contentType);
      payload.to = session.to;
    } else {
      const response = await fetch("/api/upload/voice", {
        method: "POST",
        headers: { "Content-Type": contentType },
        body: audioBlob,
      });
      const result = await response.json().catch(() => null);
      if (!response.ok || !result?.url) throw new Error(result?.error || "音频文件上传失败");
      payload.url = result.url;
      if (session.group) payload.group = session.group;
    }
    if (!hasJoined || socket?.readyState !== WebSocket.OPEN) {
      showVoiceFeedback("连接已断开，语音未发送，请重新录制", true);
      return;
    }

    if (session.channel !== getChannelKey() || session.connection !== socket) {
      showVoiceFeedback("对话已切换，语音未发送，请重新录制", true);
      return;
    }
    socket.send(JSON.stringify(payload));
    showVoiceFeedback("语音已发送");
    playSendSound();
  } catch (error) {
    showVoiceFeedback(error.message || "语音上传失败，请稍后重试", true);
  } finally {
    setVoiceButtonIdle();
  }
}

// ==========================================
// 14. 事件监听与绑定
// ==========================================

function setAuthMode(mode) {
  currentAuthMode = mode;
  tabLogin?.classList.toggle("active", mode === "login");
  tabRegister?.classList.toggle("active", mode === "register");
  tabGuest?.classList.toggle("active", mode === "guest");

  if (mode === "guest") {
    passwordGroup?.classList.add("hidden");
    if (nicknameLabel) nicknameLabel.textContent = "游客昵称";
    if (loginButtonText) loginButtonText.textContent = "游客体验进入";
    nicknameInput.placeholder = "例如：体验者007";
  } else if (mode === "register") {
    passwordGroup?.classList.remove("hidden");
    if (nicknameLabel) nicknameLabel.textContent = "注册用户名";
    if (loginButtonText) loginButtonText.textContent = "立即注册账号";
    nicknameInput.placeholder = "例如：极客小明";
  } else {
    passwordGroup?.classList.remove("hidden");
    if (nicknameLabel) nicknameLabel.textContent = "用户名 / 账号";
    if (loginButtonText) loginButtonText.textContent = "安全登录进入";
    nicknameInput.placeholder = "例如：张三";
  }
  setLoginError("");
}

tabLogin?.addEventListener("click", () => setAuthMode("login"));
tabRegister?.addEventListener("click", () => setAuthMode("register"));
tabGuest?.addEventListener("click", () => setAuthMode("guest"));

loginForm.addEventListener("submit", (event) => {
  event.preventDefault();
  const value = nicknameInput.value.trim();

  if (!value) {
    setLoginError("请输入用户名后再进入聊天室");
    nicknameInput.focus();
    return;
  }

  const pass = passwordInput ? passwordInput.value : "";
  if (currentAuthMode === "register") {
    if (!pass || pass.length < 3) {
      setLoginError("注册密码至少需要 3 个字符");
      passwordInput?.focus();
      return;
    }
  } else if (currentAuthMode === "login") {
    if (!pass) {
      setLoginError("请输入密码（游客请点击上方「游客体验」）");
      passwordInput?.focus();
      return;
    }
  }

  nickname = value;
  currentPassword = pass;
  retryCount = 0;
  connect(false);
});

nicknameInput.addEventListener("input", () => {
  if (loginError.textContent) setLoginError("");
});
if (passwordInput) {
  passwordInput.addEventListener("input", () => {
    if (loginError.textContent) setLoginError("");
  });
}

if (logoutButton) {
  logoutButton.addEventListener("click", () => {
    localStorage.removeItem("chatroom_token");
    sessionToken = "";
    intentionalClose = true;
    socket?.close();
    showLoginView("已安全退出登录");
  });
}

themeToggle.addEventListener("click", () => {
  const nextTheme = document.documentElement.classList.contains("dark") ? "light" : "dark";
  applyTheme(nextTheme, true);
});

if (soundToggle) {
  soundToggle.addEventListener("click", toggleSound);
}

if (cancelReplyButton) {
  cancelReplyButton.addEventListener("click", clearReplyTo);
}

if (imageButton && imageFileInput) {
  imageButton.addEventListener("click", () => {
    if (imageButton.disabled) return;
    imageFileInput.click();
  });
  imageFileInput.addEventListener("change", (e) => {
    const file = e.target.files?.[0];
    if (file) {
      void uploadAndSendImage(file);
      imageFileInput.value = "";
    }
  });
}

if (lightboxClose) {
  lightboxClose.addEventListener("click", closeLightbox);
}
if (imageLightbox) {
  imageLightbox.querySelector(".lightbox-backdrop")?.addEventListener("click", closeLightbox);
}

// 粘贴剪贴板图片支持 (Ctrl+V)
window.addEventListener("paste", (event) => {
  if (!hasJoined || socket?.readyState !== WebSocket.OPEN) return;
  const items = event.clipboardData?.items;
  if (!items) return;

  for (let i = 0; i < items.length; i++) {
    const item = items[i];
    if (item.type.startsWith("image/")) {
      const file = item.getAsFile();
      if (file) {
        event.preventDefault();
        void uploadAndSendImage(file);
        break;
      }
    }
  }
});

// 拖拽图片支持
window.addEventListener("dragover", (e) => {
  e.preventDefault();
});
window.addEventListener("drop", (e) => {
  e.preventDefault();
  if (!hasJoined || socket?.readyState !== WebSocket.OPEN) return;
  const file = e.dataTransfer?.files?.[0];
  if (file) {
    const mime = getMimeTypeForImage(file);
    if (mime.startsWith("image/")) {
      void uploadAndSendImage(file);
    }
  }
});

darkModeQuery.addEventListener?.("change", (event) => {
  if (!storedTheme()) applyTheme(event.matches ? "dark" : "light");
});

groupToggleButton.addEventListener("click", () => {
  const willOpen = groupPanel.hidden;
  groupPanel.hidden = !willOpen;
  groupToggleButton.setAttribute("aria-expanded", String(willOpen));
  if (willOpen && composerEnabled) {
    if (groupAccount) {
      requestGroup("list");
    } else {
      setGroupFeedback("请使用注册账号和密码登录后使用群组。");
    }
    groupNameInput.focus();
  }
});

groupManageButton.addEventListener("click", () => {
  if (!activeGroup) return;
  groupManageTitle.textContent = `${activeGroup} · 群管理`;
  groupManageStatus.textContent = "";
  groupDetails.replaceChildren();
  groupManageDialog.showModal();
  requestGroup("details", activeGroup);
});

globalChannelButton.addEventListener("click", () => switchChannel());
globalUserItem.addEventListener("click", () => switchChannel());

groupForm.addEventListener("submit", (event) => {
  event.preventDefault();
  const group = groupNameInput.value.trim();
  if (!group) {
    setGroupFeedback("请输入群名后再加入", true);
    groupNameInput.focus();
    return;
  }
  if (socket?.readyState !== WebSocket.OPEN || !hasJoined) {
    setGroupFeedback("连接尚未就绪，请稍后重试", true);
    return;
  }
  if (joinedGroupNames.has(group)) {
    setGroupFeedback(`你已经在群 ${group} 中`);
    switchChannel(group);
    return;
  }

  if (!groupAccount) {
    setGroupFeedback("请使用注册账号和密码登录后使用群组", true);
    return;
  }
  const action = event.submitter?.value === "create" ? "create" : "apply";
  if (action === "apply") {
    openRequestReason("group", group);
  } else {
    requestGroup("create", group);
    setGroupFeedback("正在创建群…");
  }
});

groupNameInput.addEventListener("input", () => {
  if (groupFeedback.textContent) setGroupFeedback("");
});

stickerButton.addEventListener("click", () => {
  if (stickerButton.disabled) return;
  const willOpen = stickerPanel.hidden;
  stickerPanel.hidden = !willOpen;
  stickerButton.setAttribute("aria-expanded", String(willOpen));
  if (willOpen) {
    renderCustomStickers();
    stickerPanel.querySelector("div:not([hidden]) > button:not([hidden]):not(:disabled)")?.focus();
  }
});

document.addEventListener("click", (event) => {
  if (!event.target.closest(".sticker-wrap")) closeStickerPanel();
});

document.addEventListener("keydown", (event) => {
  if (event.key === "Escape") {
    if (!stickerPanel.hidden) {
      closeStickerPanel();
      stickerButton.focus();
    }
    if (imageLightbox && !imageLightbox.hidden) {
      closeLightbox();
    }
  }
});

messageForm.addEventListener("submit", (event) => {
  event.preventDefault();
  sendCurrentMessage();
});

messageInput.addEventListener("input", () => {
  resizeMessageInput();
  updateSendButtonState();
  notifyTyping();
});

messageInput.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && !event.shiftKey && !event.isComposing) {
    event.preventDefault();
    sendCurrentMessage();
  }
});

voiceButton.addEventListener("click", () => {
  if (recordingSession?.recorder.state === "recording") {
    stopVoiceRecording();
  } else {
    void startVoiceRecording();
  }
});

voiceFileInput.addEventListener("change", () => {
  const file = voiceFileInput.files[0];
  voiceFileInput.value = "";
  if (!file?.size || !hasJoined || voiceBusy) return;
  const extension = file.name.split(".").pop().toLowerCase();
  const formats = { wav: "audio/wav", ogg: "audio/ogg", webm: "audio/webm", mp3: "audio/mpeg", m4a: "audio/mp4" };
  const contentType = formats[extension] || file.type;
  void sendVoiceAudio(file, { channel: getChannelKey(), to: activeDm, group: activeGroup, connection: socket }, contentType);
});

retryButton.addEventListener("click", () => {
  retryCount = 0;
  connect(true);
});

window.addEventListener("offline", () => {
  if (intentionalClose) return;
  if (hasJoined || loginPending) handleConnectionLoss("网络已断开");
});
window.addEventListener("online", () => {
  if (!hasJoined || socket) return;
  retryCount = 0;
  connect(true);
});

window.visualViewport?.addEventListener("resize", updateViewportHeight);
window.visualViewport?.addEventListener("scroll", updateViewportHeight);
window.addEventListener("resize", updateViewportHeight);
window.addEventListener("focus", () => {
  if (!activeGroup) stopMentionTitleAlert();
});

if (notificationToggle) {
  notificationToggle.addEventListener("click", () => {
    void toggleDesktopNotification();
  });
}

window.addEventListener("beforeinstallprompt", (e) => {
  e.preventDefault();
  deferredInstallPrompt = e;
  if (pwaInstallButton) {
    pwaInstallButton.hidden = false;
  }
});

if (pwaInstallButton) {
  pwaInstallButton.addEventListener("click", async () => {
    if (deferredInstallPrompt) {
      deferredInstallPrompt.prompt();
      const choice = await deferredInstallPrompt.userChoice;
      if (choice.outcome === "accepted") {
        pwaInstallButton.hidden = true;
      }
      deferredInstallPrompt = null;
    }
  });
}

window.addEventListener("appinstalled", () => {
  if (pwaInstallButton) pwaInstallButton.hidden = true;
  deferredInstallPrompt = null;
  appendSystemMessage("🎉 桌面应用安装成功！已添加至系统开始菜单与桌面");
});

if ("serviceWorker" in navigator) {
  window.addEventListener("load", () => {
    navigator.serviceWorker.register("/sw.js").catch(() => {});
  });
}

initializeTheme();
updateSoundButton();
updateNotificationButton();
resizeMessageInput();
updateSendButtonState();
updateViewportHeight();
renderJoinedGroups();
renderCurrentChannel();
renderStickerPanel(FALLBACK_STICKERS);
void loadStickers();

// 如果本地保存有已认证的 Token 与昵称，尝试自动恢复会话
if (sessionToken && localStorage.getItem("chatroom_nickname")) {
  nickname = localStorage.getItem("chatroom_nickname");
  currentAuthMode = "token";
  connect(false);
}

// ==========================================
// Phase 3: 全文搜索逻辑与快捷键绑定
// ==========================================
function escapeSearchHtml(str) {
  return String(str || "").replace(/[&<>"']/g, (m) => ({
    "&": "&amp;",
    "<": "&lt;",
    ">": "&gt;",
    '"': "&quot;",
    "'": "&#39;"
  }[m]));
}

const searchToggle = document.getElementById("search-toggle");
const searchDrawer = document.getElementById("search-drawer");
const closeSearchDrawer = document.getElementById("close-search-drawer");
const searchInput = document.getElementById("search-input");
const searchActionBtn = document.getElementById("search-action-btn");
const searchResultsList = document.getElementById("search-results-list");

const contactSuggestions = document.getElementById("contact-suggestions");
const contactFeedback = document.getElementById("contact-feedback");
let contactSearchTimer;
let contactSearchId = 0;

function clearContactSearch() {
  clearTimeout(contactSearchTimer);
  contactSearchId += 1;
  contactSuggestions.replaceChildren();
  contactFeedback.textContent = "";
}

function scheduleContactSearch() {
  clearContactSearch();
  const value = searchInput.value.trim();
  if (!value || value === "@" || value === "#") return;
  if (!groupAccount) {
    contactFeedback.textContent = "登录注册账号后可查找好友和群组。";
    return;
  }
  const id = contactSearchId;
  contactSearchTimer = setTimeout(() => requestContacts("suggest", value, id), 280);
}

function renderContactSuggestions(payload) {
  contactSuggestions.replaceChildren();
  const action = (row, text, callback) => {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = text;
    button.addEventListener("click", callback);
    row.append(button);
  };
  groupSection(contactSuggestions, "用户", payload.users, (row, user) => {
    row.append(`${user.username} · ${user.online ? "在线" : "离线"}`);
    action(row, "私聊", () => {
      switchDm(user.username);
      toggleSearchDrawer(false);
    });
    if (user.relation === "friend") {
      action(row, "移除好友", () => requestContacts("remove", user.username));
    } else if (user.relation === "outgoing") {
      row.append(" · 待对方同意");
    } else if (user.relation === "incoming") {
      action(row, "查看申请", showFriendRequests);
    } else {
      action(row, "申请好友", () => openRequestReason("friend", user.username));
    }
  });
  groupSection(contactSuggestions, "群组", payload.groups, (row, group) => {
    const label = group.role ? "已加入" : (group.status === "pending" ? "待审批" :
      group.legacy === "yes" ? "待恢复群主" : group.status === "rejected" ? "未通过" : "可申请");
    row.append(`${group.name} · ${label}`);
    if (group.role) {
      action(row, "进入群", () => {
        joinedGroupNames.add(group.name);
        renderJoinedGroups();
        switchChannel(group.name);
        toggleSearchDrawer(false);
      });
    } else if (group.status !== "pending") {
      action(row, "申请加入", () => {
        toggleSearchDrawer(false);
        if (groupPanel.hidden) groupToggleButton.click();
        groupNameInput.value = group.name;
        openRequestReason("group", group.name);
      });
    }
  });
  if (!payload.users.length && !payload.groups.length) {
    contactFeedback.textContent = "没有匹配此前缀的用户或群组。";
  }
}

function handleContactResult(payload) {
  if (payload.action === "suggest") {
    if (payload.id !== contactSearchId || searchDrawer.hidden) return;
    if (payload.error) contactFeedback.textContent = payload.error;
    else renderContactSuggestions(payload);
    return;
  }
  if (payload.error) {
    if (!searchDrawer.hidden && payload.action !== "list") contactFeedback.textContent = payload.error;
    if (friendRequestsDialog.open) friendRequestsStatus.textContent = payload.error;
    return;
  }
  personalContacts = payload.contacts;
  incomingFriendRequests = payload.incoming;
  outgoingFriendRequests = payload.outgoing;
  renderFriendRequests();
  renderOnlineUsers(personalContacts);
  if (friendRequestsDialog.open && payload.action !== "list") {
    friendRequestsStatus.textContent = ({ approve: "已同意", reject: "已拒绝" })[payload.action] || "";
  }
  if (payload.action !== "list" && !searchDrawer.hidden) {
    scheduleContactSearch();
    contactFeedback.textContent = ({ add: "已发送好友申请", remove: "已移除好友",
      approve: "已同意好友申请", reject: "已拒绝好友申请" })[payload.action] || "";
  }
}

function appendApplicationReason(row, reason) {
  const text = document.createElement("p");
  text.className = "application-reason";
  text.textContent = reason || "未附申请理由";
  row.append(text);
}

function renderFriendRequests() {
  friendRequestsButton.textContent = incomingFriendRequests.length
    ? `好友申请 ${incomingFriendRequests.length}` : "好友申请";
  friendRequestsList.replaceChildren();
  if (!incomingFriendRequests.length && !outgoingFriendRequests.length) {
    friendRequestsList.textContent = "暂无待处理申请";
    return;
  }
  groupSection(friendRequestsList, "收到的申请", incomingFriendRequests, (row, request) => {
    row.append(request.username);
    for (const [label, action] of [["同意", "approve"], ["拒绝", "reject"]]) {
      const button = document.createElement("button");
      button.type = "button";
      button.textContent = label;
      button.addEventListener("click", () => requestContacts(action, request.username));
      row.append(button);
    }
    appendApplicationReason(row, request.reason);
  });
  groupSection(friendRequestsList, "发出的申请", outgoingFriendRequests, (row, request) => {
    row.textContent = `${request.username} · 待对方同意`;
  });
}

function showFriendRequests() {
  friendRequestsStatus.textContent = groupAccount ? "" : "请使用注册账号登录后查看。";
  renderFriendRequests();
  friendRequestsDialog.showModal();
  requestContacts("list");
}

function openRequestReason(kind, target) {
  pendingReasonRequest = { kind, target };
  document.getElementById("request-reason-title").textContent = kind === "group"
    ? `申请加入 ${target}` : `申请添加 ${target}`;
  requestReasonForm.reset();
  requestReasonStatus.textContent = "";
  requestReasonDialog.showModal();
  requestReasonInput.focus();
}

friendRequestsButton.addEventListener("click", showFriendRequests);
document.getElementById("request-reason-cancel").addEventListener("click", () => requestReasonDialog.close());
requestReasonForm.addEventListener("submit", event => {
  event.preventDefault();
  const reason = requestReasonInput.value.trim();
  if (!reason) {
    requestReasonStatus.textContent = "请填写申请理由";
    return;
  }
  if (!pendingReasonRequest || !groupAccount || socket?.readyState !== WebSocket.OPEN) {
    requestReasonStatus.textContent = "尚未连接，请登录后重试";
    return;
  }
  const { kind, target } = pendingReasonRequest;
  if (kind === "group") {
    requestGroup("apply", target, "", reason);
    setGroupFeedback("正在提交申请…");
  } else {
    requestContacts("add", target, 0, reason);
    contactFeedback.textContent = "正在提交好友申请…";
  }
  requestReasonDialog.close();
});

function toggleSearchDrawer(open) {
  if (!searchDrawer) return;
  const shouldOpen = open !== undefined ? open : searchDrawer.hidden;
  searchDrawer.hidden = !shouldOpen;
  if (!shouldOpen) clearContactSearch();
  if (shouldOpen) {
    scheduleContactSearch();
    searchInput?.focus();
    searchInput?.select();
  }
}

async function performSearch() {
  if (!searchInput || !searchResultsList) return;
  const q = searchInput.value.trim();
  if (!q) {
    searchResultsList.innerHTML = '<div class="search-placeholder">请输入搜索关键词</div>';
    return;
  }
  searchResultsList.innerHTML = '<div class="search-placeholder">正在检索全量消息库...</div>';
  try {
    const res = await fetch(`/api/search?q=${encodeURIComponent(q)}&limit=50`);
    if (!res.ok) throw new Error("搜索服务响应失败");
    const data = await res.json();
    const results = data.results || [];
    if (results.length === 0) {
      searchResultsList.innerHTML = `<div class="search-placeholder">未找到包含 "${escapeSearchHtml(q)}" 的历史消息</div>`;
      return;
    }
    searchResultsList.replaceChildren();
    for (const item of results) {
      const card = document.createElement("div");
      card.className = "search-result-card";

      const header = document.createElement("div");
      header.className = "search-result-header";

      const user = document.createElement("span");
      user.className = "search-result-user";
      user.textContent = item.from || "用户";

      const chBadge = document.createElement("span");
      chBadge.className = "search-result-channel";
      chBadge.textContent = item.group ? `群 ${item.group}` : (item.to ? "私聊" : "全局");

      const time = document.createElement("span");
      time.className = "search-result-time";
      time.textContent = item.ts ? new Date(item.ts).toLocaleTimeString("zh-CN", { hour: "2-digit", minute: "2-digit" }) : "";

      header.append(user, chBadge, time);

      const text = document.createElement("div");
      text.className = "search-result-text";
      const rawText = item.text || (item.url ? "[富媒体图片/语音]" : "");

      // 关键词高亮
      try {
        const regex = new RegExp(`(${q.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")})`, "gi");
        text.innerHTML = escapeSearchHtml(rawText).replace(regex, '<span class="search-highlight">$1</span>');
      } catch {
        text.textContent = rawText;
      }

      card.append(header, text);

      card.addEventListener("click", () => {
        if (item.group) {
          switchChannel(item.group);
        } else if (item.to) {
          const peer = item.from === nickname ? item.to : item.from;
          switchDm(peer);
        } else {
          switchChannel(null);
        }
        toggleSearchDrawer(false);
      });

      searchResultsList.append(card);
    }
  } catch (err) {
    searchResultsList.innerHTML = `<div class="search-placeholder" style="color:var(--danger, #ef4444)">检索出错: ${escapeSearchHtml(err.message)}</div>`;
  }
}

if (searchToggle) {
  searchToggle.addEventListener("click", () => toggleSearchDrawer());
}
if (closeSearchDrawer) {
  closeSearchDrawer.addEventListener("click", () => toggleSearchDrawer(false));
}
if (searchActionBtn) {
  searchActionBtn.addEventListener("click", performSearch);
}
if (searchInput) {
  searchInput.addEventListener("input", scheduleContactSearch);
  searchInput.addEventListener("keydown", (e) => {
    if (e.key === "Enter") {
      e.preventDefault();
      performSearch();
    }
  });
}

// 快捷键 Ctrl+F / Cmd+F 切换搜索抽屉，Esc 关闭抽屉
window.addEventListener("keydown", (e) => {
  if ((e.ctrlKey || e.metaKey) && (e.key === "f" || e.key === "F")) {
    e.preventDefault();
    toggleSearchDrawer(true);
  } else if (e.key === "Escape") {
    if (searchDrawer && !searchDrawer.hidden) toggleSearchDrawer(false);
    if (resetPasswordModal && !resetPasswordModal.hidden) resetPasswordModal.hidden = true;
    if (recoveryKeyModal && !recoveryKeyModal.hidden) recoveryKeyModal.hidden = true;
  }
});

// ==========================================
// 密保恢复码与自主重置密码逻辑
// ==========================================

function showRecoveryKeyModal(key) {
  if (!recoveryKeyModal || !displayRecoveryKey) return;
  displayRecoveryKey.textContent = key;
  if (copyRecoveryFeedback) copyRecoveryFeedback.hidden = true;
  recoveryKeyModal.hidden = false;
}

if (copyRecoveryKeyBtn && displayRecoveryKey) {
  copyRecoveryKeyBtn.addEventListener("click", async () => {
    const text = displayRecoveryKey.textContent;
    if (!text) return;
    try {
      await navigator.clipboard.writeText(text);
      if (copyRecoveryFeedback) copyRecoveryFeedback.hidden = false;
      copyRecoveryKeyBtn.textContent = "✓ 已复制";
      setTimeout(() => {
        if (copyRecoveryKeyBtn) copyRecoveryKeyBtn.textContent = "📋 复制恢复码";
      }, 2500);
    } catch {
      // Fallback
      prompt("请手动复制您的安全恢复码：", text);
    }
  });
}

if (closeRecoveryModalBtn) {
  closeRecoveryModalBtn.addEventListener("click", () => {
    if (recoveryKeyModal) recoveryKeyModal.hidden = true;
  });
}

if (forgotPasswordLink) {
  forgotPasswordLink.addEventListener("click", () => {
    if (!resetPasswordModal) return;
    if (resetPasswordError) resetPasswordError.hidden = true;
    if (resetPasswordSuccess) resetPasswordSuccess.hidden = true;
    if (resetKeyInput) resetKeyInput.value = "";
    if (resetNewpassInput) resetNewpassInput.value = "";

    const currentNick = nicknameInput ? nicknameInput.value.trim() : "";
    if (resetUsernameInput) {
      resetUsernameInput.value = currentNick;
      if (currentNick && resetKeyInput) {
        setTimeout(() => resetKeyInput.focus(), 100);
      } else {
        setTimeout(() => resetUsernameInput.focus(), 100);
      }
    }
    resetPasswordModal.hidden = false;
  });
}

if (cancelResetBtn && resetPasswordModal) {
  cancelResetBtn.addEventListener("click", () => {
    resetPasswordModal.hidden = true;
  });
}

if (resetPasswordForm) {
  resetPasswordForm.addEventListener("submit", async (e) => {
    e.preventDefault();
    const username = resetUsernameInput ? resetUsernameInput.value.trim() : "";
    const recoveryKey = resetKeyInput ? resetKeyInput.value.trim() : "";
    const newPassword = resetNewpassInput ? resetNewpassInput.value : "";

    if (resetPasswordError) resetPasswordError.hidden = true;
    if (resetPasswordSuccess) resetPasswordSuccess.hidden = true;

    if (!username) {
      if (resetPasswordError) {
        resetPasswordError.textContent = "请输入要重置的用户名";
        resetPasswordError.hidden = false;
      }
      resetUsernameInput?.focus();
      return;
    }
    if (!recoveryKey) {
      if (resetPasswordError) {
        resetPasswordError.textContent = "请输入您的密保恢复码";
        resetPasswordError.hidden = false;
      }
      resetKeyInput?.focus();
      return;
    }
    if (!newPassword || newPassword.length < 3) {
      if (resetPasswordError) {
        resetPasswordError.textContent = "新密码长度至少需要 3 个字符";
        resetPasswordError.hidden = false;
      }
      resetNewpassInput?.focus();
      return;
    }

    if (submitResetBtn) submitResetBtn.disabled = true;

    try {
      const res = await fetch("/api/auth/reset_password", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({
          username,
          recovery_key: recoveryKey,
          new_password: newPassword,
        }),
      });
      const data = await res.json();
      if (!res.ok || data.error) {
        throw new Error(data.error || `HTTP ${res.status}`);
      }

      if (resetPasswordSuccess) {
        resetPasswordSuccess.textContent = "✓ 密码重置成功！正在返回登录界面…";
        resetPasswordSuccess.hidden = false;
      }

      setTimeout(() => {
        if (resetPasswordModal) resetPasswordModal.hidden = true;
        setAuthMode("login");
        if (nicknameInput) nicknameInput.value = username;
        if (passwordInput) {
          passwordInput.value = "";
          passwordInput.focus();
        }
        setLoginError("密码已成功重置，请输入新密码登录");
        loginError.style.color = "var(--success, #22c55e)";
        setTimeout(() => {
          loginError.style.color = "";
        }, 5000);
      }, 1400);
    } catch (err) {
      if (resetPasswordError) {
        resetPasswordError.textContent = `重置失败: ${err.message}`;
        resetPasswordError.hidden = false;
      }
    } finally {
      if (submitResetBtn) submitResetBtn.disabled = false;
    }
  });
}



