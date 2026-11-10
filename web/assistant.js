const assistant = Object.fromEntries([
  "open", "dialog", "form", "action", "material", "instruction-label", "instruction",
  "file", "chat", "material-hint", "city-label", "city", "news-hint", "run", "download",
  "status", "result",
].map(key => [key, document.getElementById(`assistant-${key}`)]));
const assistantEncoder = new TextEncoder();
const assistantDesktopLayout = matchMedia("(min-width: 1050px)");
let assistantRequest = null;
let assistantDownload = null;
let assistantSequence = 0;
let assistantServerAvailable = false;

function updateAssistantFields() {
  const action = assistant.action.value;
  const chart = action === "chart";
  assistant.material.hidden = action === "weather" || action === "news";
  assistant["instruction-label"].hidden = chart;
  assistant["city-label"].hidden = action !== "weather";
  assistant.city.required = action === "weather";
  assistant["news-hint"].hidden = action !== "news";
  assistant.file.accept = chart ? ".csv,.tsv" : ".txt,.md,.csv,.tsv,.json,.log";
  assistant["material-hint"].textContent = chart
    ? "图表在本机生成。选择当前对话，或上传 UTF-8 CSV/TSV（第一列为名称，第二列为数值，最多 20 行数据）。"
    : "仅发送所选内容给 DeepSeek。请确认你有权分享这些资料。支持 UTF-8 文本文件，单个文件上限 24 KiB。";
}

function finishAssistant(message = "", state = "") {
  clearTimeout(assistantRequest?.timer);
  assistantRequest = null;
  assistant.run.disabled = false;
  assistant.status.textContent = message;
  assistant.status.dataset.state = state;
}

function interruptAssistant() {
  assistantServerAvailable = false;
  if (assistantRequest) finishAssistant("连接已断开，请重新连接后重试。", "error");
}

function resetAssistant() {
  assistantServerAvailable = false;
  finishAssistant();
  assistant.dialog.close();
  assistant.form.reset();
  clearAssistantResult();
}

function clearAssistantResult() {
  assistant.result.replaceChildren();
  assistant.result.hidden = true;
  assistant.download.hidden = true;
  assistantDownload = null;
}

function assistantChatRows() {
  return [...messages.querySelectorAll(".message-row[data-message-text]")]
    .filter(row => row.dataset.messageText.trim())
    .slice(-50);
}

async function readAssistantFile(file, extensions) {
  if (!file) return "";
  if (!extensions.test(file.name)) throw new Error("文件格式不受支持，请查看输入框下方的说明。");
  if (file.size > 24 * 1024) throw new Error("文件超过 24 KiB，请先缩小文件。");
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(await file.arrayBuffer());
  } catch {
    throw new Error("无法读取文件，请另存为 UTF-8 文本后重试。");
  }
}

function assistantMaterial(file, content, rows) {
  const fileBlock = file ? `文件 ${file.name}\n${content}` : "";
  const chatLines = [];
  const chatHeading = "\n\n当前对话摘录（按时间顺序）\n";
  let bytes = assistantEncoder.encode(fileBlock + chatHeading).length;
  for (const row of [...rows].reverse()) {
    const timestamp = Number(row.dataset.messageTs);
    const time = timestamp ? new Date(timestamp).toLocaleString() : "";
    const line = `${time} ${row.dataset.messageFrom}：${row.dataset.messageText}\n`;
    bytes += assistantEncoder.encode(line).length;
    if (bytes > 32768) break;
    chatLines.push(line);
  }
  if (rows.length && !chatLines.length) {
    throw new Error("最近一条文本消息超出资料上限，请减少文件内容或取消选择对话。");
  }
  return fileBlock + (chatLines.length ? chatHeading + chatLines.reverse().join("") : "");
}

function parseAssistantChart(content, delimiter) {
  const rows = [];
  let row = [];
  let field = "";
  let quoted = false;
  const input = content + "\n";
  for (let i = 0; i < input.length; i += 1) {
    const ch = input[i];
    if (quoted) {
      if (ch !== '"') field += ch;
      else if (input[i + 1] === '"') {
        field += '"';
        i += 1;
      } else quoted = false;
    } else if (ch === '"' && field === "") {
      quoted = true;
    } else if (ch === delimiter || ch === "\n" || ch === "\r") {
      row.push(field.trim());
      field = "";
      if (ch === delimiter) continue;
      if (ch === "\r" && input[i + 1] === "\n") i += 1;
      if (row.some(Boolean)) rows.push(row);
      row = [];
    } else {
      field += ch;
    }
  }
  if (quoted) throw new Error("表格包含未闭合的引号。");
  const number = value => typeof value === "string" && /^[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?$/i.test(value) &&
    Number.isFinite(Number(value));
  const data = rows[0]?.length >= 2 && !number(rows[0][1]) ? rows.slice(1) : rows;
  if (data.length < 1 || data.length > 20 || data.some(([label, value]) => !label || !number(value))) {
    throw new Error("请提供 1–20 行有效数据，第一列为名称，第二列为数值，可包含表头。");
  }
  return data.map(([label, value]) => [label, Number(value)]);
}

function showAssistantChart(title, rows) {
  const element = (tag, attrs, label) => {
    const node = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [key, value] of Object.entries(attrs)) node.setAttribute(key, value);
    if (label) node.textContent = label;
    return node;
  };
  const height = 56 + rows.length * 32;
  const svg = element("svg", {
    width: 680, height, viewBox: `0 0 680 ${height}`, role: "img", "aria-label": title,
    "font-family": "system-ui, sans-serif", "font-size": 15,
  });
  const maxMagnitude = Math.max(1, ...rows.map(([, value]) => Math.abs(value)));
  const values = rows.map(([, value]) => value / maxMagnitude);
  const min = Math.min(0, ...values);
  const max = Math.max(0, ...values);
  const position = value => 210 + (value - min) * 350 / (max - min || 1);
  const zero = position(0);
  svg.append(
    element("rect", { width: 680, height, rx: 12, fill: "#f1f5f9" }),
    element("text", { x: 16, y: 28, fill: "#0f172a", "font-weight": 700 }, title),
    element("line", { x1: zero, x2: zero, y1: 40, y2: height - 12, stroke: "#94a3b8" }),
  );
  for (const [index, [label, value]] of rows.entries()) {
    const y = 55 + index * 32;
    const x = position(values[index]);
    const labelChars = [...label];
    const caption = element("text", { x: 16, y: y + 5, fill: "#0f172a" },
      labelChars.length > 11 ? labelChars.slice(0, 11).join("") + "…" : label);
    caption.append(element("title", {}, label));
    svg.append(caption,
      element("rect", { x: Math.min(zero, x), y: y - 9, width: Math.abs(x - zero), height: 18,
        rx: 3, fill: value < 0 ? "#9f345c" : "#4863cc" }),
      element("text", { x: 575, y: y + 5, fill: "#0f172a" },
        new Intl.NumberFormat("zh-CN", { maximumSignificantDigits: 6, notation: "compact" }).format(value)),
    );
  }
  assistant.result.append(svg);
  assistantDownload = ["图表.svg", new XMLSerializer().serializeToString(svg), "image/svg+xml"];
}

function showAssistantText(text) {
  const content = document.createElement("pre");
  content.textContent = text;
  assistant.result.append(content);
}

function showAssistantWeather({ place, region, country, timezone, current, daily, stale }) {
  const code = current.weather_code;
  const conditions = new Map([[0, "晴"], [1, "大致晴朗"], [2, "多云"], [3, "阴"],
    [45, "雾"], [48, "雾凇"], [51, "毛毛雨"], [53, "毛毛雨"], [55, "毛毛雨"],
    [56, "冻毛毛雨"], [57, "冻毛毛雨"], [61, "小雨"], [63, "中雨"], [65, "大雨"],
    [66, "冻雨"], [67, "冻雨"], [71, "小雪"], [73, "中雪"], [75, "大雪"],
    [77, "雪粒"], [80, "阵雨"], [81, "阵雨"], [82, "强阵雨"], [85, "阵雪"],
    [86, "强阵雪"], [95, "雷暴"], [96, "雷暴伴冰雹"], [99, "雷暴伴冰雹"]]);
  const unit = (value, suffix) => Number.isFinite(value) ? `${value}${suffix}` : "暂无";
  const location = [...new Set([place, region, country].filter(Boolean))].join(" · ");
  const element = (tag, className, text) => {
    const node = document.createElement(tag);
    if (className) node.className = className;
    if (text) node.textContent = text;
    return node;
  };
  const card = element("section", "assistant-weather");
  const heading = element("div", "assistant-weather-heading");
  heading.append(
    element("h3", "assistant-weather-location", location),
    element("p", "assistant-weather-conditions", conditions.get(code) || "天气状况暂无"),
    element("strong", "assistant-weather-temp", unit(current.temperature_2m, " °C")),
  );
  const metrics = element("dl", "assistant-weather-metrics");
  for (const [label, value] of [
    ["体感", unit(current.apparent_temperature, " °C")],
    ["湿度", unit(current.relative_humidity_2m, "%")],
    ["最低", unit(daily.temperature_2m_min?.[0], " °C")],
    ["最高", unit(daily.temperature_2m_max?.[0], " °C")],
    ["降水概率", unit(daily.precipitation_probability_max?.[0], "%")],
  ]) {
    const metric = element("div");
    metric.append(element("dt", "", label), element("dd", "", value));
    metrics.append(metric);
  }
  const source = element("a", "", "Open-Meteo");
  source.href = "https://open-meteo.com/";
  source.target = "_blank";
  source.rel = "noopener noreferrer";
  const note = element("p", "assistant-weather-note", `${current.time.replace("T", " ")}（${timezone}） · `);
  note.append(source);
  card.append(heading, metrics, note);
  if (stale) card.append(element("p", "assistant-weather-note assistant-weather-stale", "天气源暂不可用，显示最近一次成功获取的数据。"));
  assistant.result.append(card);
}

function showAssistantNews(feed) {
  const xml = new DOMParser().parseFromString(feed, "application/xml");
  if (xml.querySelector("parsererror")) throw new Error("新闻源返回了无法读取的内容。");
  const today = new Date().toDateString();
  const latest = [...xml.querySelectorAll("channel > item")].map(item => ({
    title: item.querySelector("title")?.textContent.trim(),
    link: item.querySelector("link")?.textContent.trim(),
    time: new Date(item.querySelector("pubDate")?.textContent),
  })).filter(item => item.title && /^https:\/\/(www\.)?bbc\.(com|co\.uk)\//i.test(item.link) &&
    item.time.toDateString() === today).sort((a, b) => b.time - a.time).slice(0, 8);
  if (!latest.length) {
    showAssistantText("BBC 国际新闻源暂无符合设备当地日期的条目。");
    return;
  }
  const list = document.createElement("ol");
  for (const item of latest) {
    const row = document.createElement("li");
    const link = document.createElement("a");
    link.href = item.link;
    link.target = "_blank";
    link.rel = "noopener noreferrer";
    link.textContent = item.title;
    row.append(link, ` · ${item.time.toLocaleTimeString("zh-CN", { hour: "2-digit", minute: "2-digit" })}`);
    list.append(row);
  }
  assistant.result.append(list);
}

function revealAssistantResult() {
  assistant.result.hidden = false;
  assistant.download.hidden = !assistantDownload;
  finishAssistant("已完成", "ready");
}

function receiveAssistantResult(payload) {
  if (!assistantRequest || assistantRequest.id !== payload.id) return;
  if (payload.error) {
    finishAssistant(payload.error, "error");
    return;
  }
  try {
    const { action } = assistantRequest;
    if (action === "weather") showAssistantWeather(payload);
    else if (action === "news") showAssistantNews(payload.feed);
    else {
      if (typeof payload.text !== "string") throw new Error("助手未返回有效内容。");
      showAssistantText(payload.text);
      assistantDownload = [action === "report" ? "分析报告.md" : "资料整理.md",
        payload.text, "text/markdown;charset=utf-8"];
    }
    revealAssistantResult();
  } catch (error) {
    finishAssistant(error.message, "error");
  }
}

function openAssistantDialog() {
  if (assistantDesktopLayout.matches) assistant.dialog.show();
  else assistant.dialog.showModal();
  assistant.open.setAttribute("aria-expanded", "true");
}

assistant.open.setAttribute("aria-expanded", "false");
assistant.open.addEventListener("click", () => {
  if (assistant.dialog.open) {
    assistant.dialog.close();
    return;
  }
  updateAssistantFields();
  openAssistantDialog();
});
assistant.dialog.addEventListener("close", () => {
  assistant.open.setAttribute("aria-expanded", String(assistant.dialog.open));
});
assistant.dialog.addEventListener("keydown", event => {
  if (event.key === "Escape" && !assistant.dialog.matches(":modal")) assistant.dialog.close();
});
assistantDesktopLayout.addEventListener("change", () => {
  if (!assistant.dialog.open) return;
  assistant.dialog.close();
  openAssistantDialog();
});
assistant.action.addEventListener("change", updateAssistantFields);
assistant.form.addEventListener("submit", async event => {
  event.preventDefault();
  if (assistantRequest) return;
  const action = assistant.action.value;
  const request = { id: `${Date.now()}-${++assistantSequence}`, action };
  assistantRequest = request;
  clearAssistantResult();
  assistant.run.disabled = true;
  assistant.status.textContent = "处理中…";
  assistant.status.dataset.state = "loading";
  try {
    const payload = { type: "assistant_tool", id: request.id, action };
    if (action === "weather") payload.city = assistant.city.value.trim();
    if (action === "chart" || action === "organize" || action === "report") {
      const file = assistant.file.files[0];
      const useChat = assistant.chat.checked;
      const rows = useChat ? assistantChatRows() : [];
      const instruction = assistant.instruction.value.trim();
      if (action === "chart" && file && useChat) throw new Error("请选择一种图表数据来源。");
      if (useChat && !rows.length) throw new Error("当前对话没有已加载的文本消息。");
      const content = await readAssistantFile(file,
        action === "chart" ? /\.(csv|tsv)$/i : /\.(txt|md|csv|tsv|json|log)$/i);
      if (assistantRequest !== request) return;
      if (action === "chart") {
        if (useChat) {
          const counts = new Map();
          for (const row of rows) {
            const name = row.dataset.messageFrom;
            counts.set(name, (counts.get(name) || 0) + 1);
          }
          showAssistantChart(`当前对话 · ${rows.length} 条文本消息 · 发言人数前 20`,
            [...counts].sort((a, b) => b[1] - a[1]).slice(0, 20));
        } else {
          showAssistantChart("表格数据柱状图", parseAssistantChart(content, /\.tsv$/i.test(file?.name) ? "\t" : ","));
        }
        revealAssistantResult();
        return;
      }
      payload.instruction = instruction;
      payload.material = assistantMaterial(file, content, rows).trim();
    }
    if (!hasJoined || socket?.readyState !== WebSocket.OPEN) {
      throw new Error("聊天室尚未连接，请连接后重试。");
    }
    if (!assistantServerAvailable) {
      throw new Error("当前聊天节点尚未更新到支持工作台的版本，柱状图仍可在本机生成。");
    }
    socket.send(JSON.stringify(payload));
    request.timer = setTimeout(() => finishAssistant("助手请求超时，请重试。", "error"), 40000);
  } catch (error) {
    if (assistantRequest === request) finishAssistant(error.message, "error");
  }
});

assistant.download.addEventListener("click", () => {
  if (!assistantDownload) return;
  const [filename, content, type] = assistantDownload;
  const url = URL.createObjectURL(new Blob([content], { type }));
  const link = document.createElement("a");
  link.href = url;
  link.download = filename;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});
