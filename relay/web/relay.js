"use strict";

const $ = id => document.getElementById(id);
const statusLabels = {queued: "待认领", inProgress: "处理中", completed: "已结案"};
const markdown = window.markdownit?.({html: false, breaks: true});
if (markdown) {
  markdown.disable("image");
  const renderLink = markdown.renderer.rules.link_open ||
    ((tokens, index, options, _env, renderer) => renderer.renderToken(tokens, index, options));
  markdown.renderer.rules.link_open = (tokens, index, options, env, renderer) => {
    tokens[index].attrSet("target", "_blank");
    tokens[index].attrSet("rel", "noopener noreferrer");
    return renderLink(tokens, index, options, env, renderer);
  };
}
const actions = {
  claim: ["认领", "checkpointMinutes", "下次更新期限（分钟）", 120],
  propose: ["邀请接手", "recipient", "接手人"],
  accept: ["接受接力", "checkpointMinutes", "下次更新期限（分钟）", 120],
  cancelOffer: ["取消邀请"],
  progress: ["记录进展", "text", "进展"],
  checkpoint: ["调整下次更新期限", "checkpointMinutes", "距现在（分钟）", 120],
  effort: ["填写该阶段实际耗时", "minutes", "总分钟数", 0],
  return: ["退回分组待认领", "group", "分组"],
  attachment: ["上传材料"],
  classify: ["修改分组和标签"],
  complete: ["结案", "text", "结论"]
};
let context;
let visibleEvent;
let lastOpenedEvent;
let listScroll = 0;
let listReady = false;
let nextCursor;
let filterTimer;
let listSequence = 0;
let detailSequence = 0;
let adminBusy = false;

function node(tag, text, className) {
  const item = document.createElement(tag);
  if (text !== undefined) item.textContent = text;
  if (className) item.className = className;
  return item;
}

function progressText(text) {
  if (!markdown) return node("p", text, "note");
  const content = node("div", undefined, "markdown-content");
  content.innerHTML = markdown.render(text);
  return content;
}

function announce(text, error = false) {
  $("notice").textContent = text;
  $("notice").classList.toggle("alert", error);
}

async function api(path, body, bearer) {
  const headers = {};
  if (bearer) headers.Authorization = "Bearer " + bearer;
  if (body) headers["Content-Type"] = "application/json";
  const response = await fetch("/api/v1" + path, {
    method: body ? "POST" : "GET", headers, body: body && JSON.stringify(body)
  });
  const data = await response.json();
  if (!response.ok) {
    const error = new Error(data.error || "请求失败");
    error.status = response.status;
    throw error;
  }
  return data;
}

function options(control, values) {
  control.replaceChildren(...values.map(([key, label]) => {
    const option = node("option", label);
    option.value = key;
    return option;
  }));
}

function member(id) {
  if (id === "@system") return "系统";
  return context.members.find(item => item.id === id)?.label || id;
}

function managesTeam() {
  return context.role === "admin" || context.role === "super_admin";
}

function groupLabel(id) {
  return Object.hasOwn(context.groupLabels, id) ? context.groupLabels[id] : id;
}

function setContext(data) {
  context = data;
  for (const [id, values] of [
    ["group-filter", [["", "全部分组"], ...Object.entries(context.groupLabels)]],
    ["owner-filter", [["", "全部处理人"], ...context.members.map(member => [member.id, member.label])]]
  ]) {
    const filter = $(id);
    const previous = filter.value;
    options(filter, values);
    if (values.some(([value]) => value === previous)) filter.value = previous;
  }
  options($("available-tags"), (context.tags || []).map(tag => [tag, tag]));
}

function plainClick(event) {
  return event.button === 0 && !event.ctrlKey && !event.metaKey && !event.shiftKey && !event.altKey;
}

function eventRow(event) {
  const row = node("tr");
  row.dataset.event = event.id;
  const number = "#" + event.id;
  const idCell = node("td", number, "event-id-column event-id");
  const link = node("a", undefined, "event-title");
  link.href = "#/events/" + event.id;
  row.addEventListener("click", click => {
    if (!plainClick(click) || click.target.closest(".event-new-tab")) return;
    click.preventDefault();
    navigate(link.hash, {fromList: true});
  });
  const heading = node("th");
  heading.scope = "row";
  link.title = event.title;
  const firstLine = node("span", undefined, "event-first-line");
  firstLine.append(node("span", number, "event-id event-id-compact"),
    node("span", event.title, "cell-text event-name"));
  link.append(firstLine);
  const latest = event.status === "completed" ? event.conclusion : event.progress;
  if (event.tags.length) {
    const tags = node("span", event.tags.join(" · "), "cell-text event-tags");
    tags.title = event.tags.join("、");
    link.append(tags);
  }
  if (latest) {
    const author = event.status !== "completed" && event.latestProgress
      ? member(event.latestProgress.actor) + " · " : "";
    link.append(node("span", author + latest, "cell-text compact-update"));
  }
  const newTab = node("a", "新标签页", "event-new-tab");
  newTab.href = link.href;
  newTab.target = "_blank";
  newTab.rel = "noopener";
  newTab.setAttribute("aria-label", "在新标签页打开 " + event.title);
  const eventLinks = node("div", undefined, "event-links");
  eventLinks.append(link, newTab);
  heading.append(eventLinks);

  const status = node("td", undefined, "event-status");
  const statusLine = node("span", undefined, "status-line");
  statusLine.append(statusBadge(event.status));
  if (Object.values(event.followup).some(Boolean)) {
    statusLine.append(node("span", "跟催", "event-followup"));
  }
  status.append(statusLine);

  const cell = (text, className, secondary) => {
    const column = node("td", undefined, className);
    const value = node("span", text, "cell-text");
    value.title = text;
    column.append(value);
    if (secondary) column.append(secondary);
    return column;
  };
  const dwell = event.status === "completed" ? "—" : formatDwell(event.dwellSeconds);
  const dates = node("td", undefined, "event-dates");
  dates.append(datedLine("提交", event.createdAt), datedLine("结束", event.completedAt));
  const update = node("td", undefined, "event-recent");
  update.append(timeElement(event.updatedAt, true));
  row.append(idCell, heading, status, cell(latest || "—", "event-update"),
    cell(groupLabel(event.group), "event-group"), cell(event.owner ? member(event.owner) : "—", "event-owner"),
    cell(member(event.reporter), "event-reporter"),
    cell("停留 " + dwell, "event-effort", node("span", "实耗 " + event.effortMinutes + " 分", "cell-text meta")),
    dates, update);
  return row;
}

async function loadList(append = false) {
  clearTimeout(filterTimer);
  const sequence = ++listSequence;
  $("event-list").removeAttribute("aria-busy");
  $("more").disabled = false;
  const from = $("date-from").value;
  const until = $("date-until").value;
  const error = $("filter-error");
  error.hidden = !from || !until || from <= until;
  if (!error.hidden) {
    error.textContent = "结束日期应等于或晚于起始日期。";
    $("more").disabled = true;
    return;
  }
  const query = new URLSearchParams();
  for (const [id, field] of [
    ["status-filter", "status"], ["group-filter", "group"], ["owner-filter", "owner"],
    ["tag-filter", "tag"], ["title-filter", "q"]
  ]) {
    const value = $(id).value.trim();
    if (value) query.set(field, value);
  }
  const [sort, order] = $("sort-filter").value.split(":");
  query.set("sort", sort);
  query.set("order", order);
  if ($("followup-filter").checked) query.set("followup", "1");
  if (from || until) query.set("dateField", $("date-filter").value);
  if (from) query.set("from", new Date(from + "T00:00:00").getTime() / 1000);
  if (until) {
    const end = new Date(until + "T00:00:00");
    end.setDate(end.getDate() + 1);
    query.set("until", end.getTime() / 1000);
  }
  if (append && nextCursor) query.set("cursor", nextCursor);
  const table = $("event-list");
  table.setAttribute("aria-busy", "true");
  $("more").disabled = true;
  try {
    const result = await api("/events?" + query);
    if (sequence !== listSequence) return;
    const list = $("events");
    const rows = result.events.map(eventRow);
    if (append) list.append(...rows);
    else list.replaceChildren(...rows);
    nextCursor = result.nextCursor;
    $("more").hidden = !nextCursor;
    $("list-empty").hidden = list.rows.length > 0;
    listReady = true;
  } catch (error) {
    if (sequence === listSequence) announce(error.message, true);
  } finally {
    if (sequence === listSequence) {
      table.removeAttribute("aria-busy");
      $("more").disabled = false;
    }
  }
}

const formatTime = unix => new Date(unix * 1000).toLocaleString("zh-CN");
const shortTime = new Intl.DateTimeFormat("zh-CN", {
  month: "2-digit", day: "2-digit", hour: "2-digit", minute: "2-digit", hourCycle: "h23"
});
const minutes = seconds => Math.floor(seconds / 60);

function timeElement(unix, compact = false) {
  if (unix == null) return node("span", "—");
  const date = new Date(unix * 1000);
  const value = node("time", compact ? shortTime.format(date) : formatTime(unix));
  value.dateTime = date.toISOString();
  if (compact) value.title = formatTime(unix);
  return value;
}

function datedLine(label, unix) {
  const line = node("div", undefined, "date-line");
  line.append(node("span", label, "date-label"), timeElement(unix, true));
  return line;
}

function statusBadge(status) {
  return node("span", statusLabels[status], "status-badge status-" + status);
}

function formatDwell(seconds) {
  const elapsed = minutes(seconds);
  if (elapsed >= 1440) return Math.floor(elapsed / 1440) + " 天";
  if (elapsed >= 60) return Math.floor(elapsed / 60) + " 小时";
  return elapsed ? elapsed + " 分钟" : "刚刚";
}

function available(event) {
  if (event.status === "completed" || context.role === "super_admin") return [];
  const actor = context.actor;
  const controls = [];
  if (event.offer?.recipient === actor) controls.push("accept");
  if ([event.offer?.sender, event.offer?.recipient].includes(actor)) controls.push("cancelOffer");
  if (event.status === "queued") {
    if (!event.offer && !context.automation) controls.push("claim");
    if (!event.offer && (!context.automation || event.reporter === actor)) controls.push("propose");
  } else if (event.owner === actor) {
    controls.push("progress", "effort", "checkpoint");
    if (!event.offer) controls.push("propose");
    if (!context.automation) controls.push("return");
    controls.push("complete");
  }
  return controls;
}

function actionForm(event, availableActions) {
  const form = node("form");
  const select = node("select");
  const label = node("label", "操作");
  label.append(select);
  options(select, availableActions.map(type => [type, actions[type][0]]));
  const fields = node("div");
  const submit = node("button", "保存操作", "primary");
  const errorText = node("p", "", "alert");
  errorText.setAttribute("role", "alert");
  const field = (name, title, control) => {
    const wrapper = node("label", title);
    control.name = name;
    control.required = true;
    wrapper.append(control);
    fields.append(wrapper);
    return control;
  };
  function renderFields() {
    fields.replaceChildren();
    errorText.textContent = "";
    const [, name, title, defaultValue] = actions[select.value];
    if (!name) return;
    if (name === "recipient" || name === "group") {
      const control = field(name, title, node("select"));
      options(control, name === "recipient"
        ? context.members.filter(item => item.id !== context.actor && !(context.automation && item.automation))
          .map(item => [item.id, item.label])
        : Object.entries(context.groups));
      if (name !== "recipient") return;
      const due = field("offerMinutes", "邀请期限（分钟）", node("input"));
      due.type = "number"; due.min = 1; due.max = 43200; due.value = 120;
    } else if (name === "text") {
      field(name, title, node("textarea")).maxLength = 5000;
    } else {
      const control = field(name, title, node("input"));
      control.type = "number"; control.min = name === "minutes" ? 0 : 1;
      control.max = name === "minutes" ? 525600 : 43200;
      control.value = name === "minutes" ? event.stages.at(-1).effortMinutes : defaultValue;
    }
  }
  select.addEventListener("change", renderFields);
  form.addEventListener("submit", async e => {
    e.preventDefault();
    submit.disabled = true;
    errorText.textContent = "";
    const command = {type: select.value, revision: event.revision};
    for (const control of fields.querySelectorAll("input,textarea,select"))
      command[control.name] = control.type === "number" ? Number(control.value) : control.value;
    try {
      const updated = await api("/events/" + event.id + "/actions", command);
      listReady = false;
      if (visibleEvent === String(event.id)) {
        ++listSequence;
        renderEvent(updated);
        announce("已保存");
      } else if (!$("list-view").hidden) {
        await loadList();
      }
    } catch (error) {
      errorText.textContent = error.status === 409
        ? error.message + "。请重新打开事件查看最新状态，当前草稿仍在此处。" : error.message;
    } finally {
      submit.disabled = false;
    }
  });
  renderFields();
  form.append(label, fields, submit, errorText);
  return form;
}

function detailHeading(text, container = $("detail")) {
  const title = node("h1", text);
  title.id = "detail-heading";
  title.tabIndex = -1;
  container.replaceChildren(title);
  return title;
}

function eventPipeline(event) {
  const pipeline = node("ol", undefined, "event-pipeline");
  pipeline.tabIndex = 0;
  pipeline.setAttribute("aria-label", "事件处理流程");
  const step = (label, state, body) => {
    const item = node("li", undefined, "pipeline-step pipeline-" + state);
    if (state === "current") item.setAttribute("aria-current", "step");
    item.append(node("strong", label), body);
    pipeline.append(item);
  };
  const submitted = node("div", undefined, "meta");
  submitted.append(member(event.reporter), node("br"), timeElement(event.createdAt, true));
  step("已提交", "done", submitted);
  event.stages.forEach((stage, index) => {
    const body = node("div", undefined, "meta");
    body.append(node("div", member(stage.owner), "pipeline-worker"),
      timeElement(stage.startedAt, true), " → ", stage.endedAt ? timeElement(stage.endedAt, true) : "当前",
      node("div", "实耗 " + stage.effortMinutes + " 分钟"));
    step(stage.endedAt ? index === 0 ? "认领处理" : "接力处理" : "当前处理中",
      stage.endedAt ? "done" : "current", body);
  });
  if (event.status === "queued" || event.offer) {
    const body = event.offer
      ? node("div", member(event.offer.recipient), "meta")
      : node("div", groupLabel(event.group), "meta");
    step(event.offer ? "待接手" : "待认领", event.status === "queued" ? "current" : "pending", body);
  }
  step(event.completedAt ? "已结案" : "结案", event.completedAt ? "current" : "pending",
    event.completedAt ? timeElement(event.completedAt, true) : node("div", "未结束", "meta"));
  return pipeline;
}

async function downloadFile(path, button, filename) {
  button.disabled = true;
  try {
    const response = await fetch(path);
    if (response.status === 403) throw new Error("处理人已变更，请刷新详情后重试。");
    if (response.status === 401) throw new Error("登录已失效，请重新登录后下载。");
    if (!response.ok) throw new Error("下载处理材料失败。");
    const archiveName = /filename=(IssueTrace-Relay-\d+-r\d+\.zip)$/.exec(response.headers.get("Content-Disposition"))?.[1];
    const url = URL.createObjectURL(await response.blob());
    const link = node("a");
    link.href = url;
    link.download = archiveName || filename;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 30000);
  } catch (error) {
    announce(error.message, true);
  } finally {
    button.disabled = false;
  }
}

function renderHistory(history, event) {
  history.replaceChildren(...event.history.toReversed().map(entry => {
    const item = node("li");
    const meta = node("div", undefined, "meta");
    meta.append(member(entry.actor), " · ", timeElement(entry.at));
    item.append(node("strong", actions[entry.type]?.[0] || entry.type), meta);
    if (entry.type === "attachment") item.append(node("p", entry.name, "note"));
    if (entry.text) item.append(entry.type === "progress" ? progressText(entry.text) : node("p", entry.text, "note"));
    return item;
  }));
}

function deskReturnPanel(event) {
  const box = node("div");
  const label = node("label", "选择 Desk 回传文件以预览");
  const input = node("input");
  input.type = "file";
  input.accept = ".itr";
  label.append(input);
  const preview = node("div");
  const message = node("p", "", "meta");
  message.setAttribute("role", "status");
  const submit = node("button", "确认提交给团队", "primary");
  submit.disabled = true;
  box.append(label, preview, message, submit);
  let pending;
  input.onchange = async () => {
    submit.disabled = true;
    pending = null;
    preview.replaceChildren();
    message.textContent = "";
    const file = input.files[0];
    if (!file) return;
    input.disabled = true;
    try {
      if (file.size > 10485760 + 65537) throw new Error("回传文件过大");
      const bytes = new Uint8Array(await file.arrayBuffer());
      const end = bytes.indexOf(10);
      if (end < 1 || end > 65536) throw new Error("无法读取回传文件头");
      const data = JSON.parse(new TextDecoder("utf-8", {fatal: true}).decode(bytes.subarray(0, end)));
      if (data.schema !== "issuetrace.desk-return" || data.version !== 1 ||
          typeof data.progress !== "string" || !data.progress.trim() ||
          !Array.isArray(data.attachments) || data.attachments.length > 100 ||
          ("minutes" in data && (!Number.isInteger(data.minutes) || data.minutes < 0 || data.minutes > 525600)))
        throw new Error("回传文件格式无效");
      if (data.eventId !== event.id || data.instanceId !== (await api("/capabilities")).instanceId ||
          data.revision !== event.revision)
        throw new Error("来源或版本不符。请刷新详情，下载最新材料并重新导入 Desk。");
      let offset = end + 1;
      const progress = node("pre", data.progress);
      progress.style.whiteSpace = "pre-wrap";
      progress.style.overflowWrap = "anywhere";
      preview.append(progress, node("p", "minutes" in data ?
        "当前环节工时将从 " + event.stages.at(-1).effortMinutes + " 改为 " + data.minutes + " 分钟" : "不修改工时"));
      for (const item of data.attachments) {
        if (typeof item.name !== "string" || !["attachment", "log"].includes(item.kind) ||
            !Number.isSafeInteger(item.size) || item.size <= 0 || item.size > bytes.length - offset)
          throw new Error("附件清单无效");
        offset += item.size;
        preview.append(node("p", item.name + " · " + item.size + " 字节"));
      }
      if (offset !== bytes.length) throw new Error("附件长度与清单不符");
      // Send only the fields shown in this preview and their exact file bytes.
      const {schema, version, instanceId, eventId, revision, minutes} = data;
      const header = {schema, version, instanceId, eventId, revision, minutes, progress: data.progress,
        attachments: data.attachments.map(({name, kind, size}) => ({name, kind, size}))};
      pending = new Blob([JSON.stringify(header), "\n", bytes.subarray(end + 1)]);
      submit.disabled = false;
    } catch (error) {
      preview.replaceChildren();
      message.textContent = error.message;
    } finally { input.disabled = false; }
  };
  submit.onclick = async () => {
    if (!pending) return;
    const detail = $("detail");
    if (detail.querySelector("form[data-edited]") &&
        !window.confirm("提交后将刷新详情，其他表单未保存的内容会丢失。仍要继续吗？")) return;
    const forms = detail.querySelectorAll("form");
    forms.forEach(form => { form.inert = true; });
    input.disabled = submit.disabled = true;
    try {
      const response = await fetch("/api/v1/events/" + event.id + "/desk-return", {
        method: "POST", headers: {"Content-Type": "application/octet-stream"}, body: pending
      });
      if ([403, 409].includes(response.status)) throw new Error("处理人或版本已变化，请刷新事件并重新核对。");
      const updated = await response.json();
      if (!response.ok) throw new Error(updated.error || "回传失败");
      listReady = false;
      if (box.isConnected && event.revision <= updated.revision) {
        renderEvent(updated);
        $("detail").prepend(node("p", "已提交 Desk 回传 · r" + updated.revision, "meta"));
      }
    } catch (error) {
      message.textContent = error.message + " 请核对处理记录后再试。";
    } finally {
      pending = null;
      forms.forEach(form => { form.inert = false; });
      input.value = "";
      input.disabled = false;
    }
  };
  return box;
}

function materialPanel(event, onUpload) {
  const panel = node("div", undefined, "material-panel");
  const listing = node("ul", undefined, "material-list");
  const empty = node("p", "暂无上传材料", "meta");
  const path = "/api/v1/events/" + event.id + "/attachments";
  const refreshList = () => {
    const files = event.attachments || [];
    empty.hidden = files.length > 0;
    listing.replaceChildren(...files.map(file => {
      const row = node("li");
      const info = node("div");
      const meta = node("div", undefined, "meta");
      const size = file.size >= 1024 * 1024 ? (file.size / (1024 * 1024)).toFixed(1) + " MiB" :
        file.size >= 1024 ? (file.size / 1024).toFixed(1) + " KiB" : file.size + " B";
      meta.append(file.kind === "log" ? "日志" : "附件", " · " + size + " · " + member(file.actor) + " · ",
        timeElement(file.uploadedAt, true));
      info.append(node("strong", file.name), meta);
      const download = node("button", "下载");
      download.type = "button";
      download.setAttribute("aria-label", "下载 " + file.name);
      download.addEventListener("click", () => downloadFile(path + "/" + file.id, download, file.name));
      row.append(info, download);
      return row;
    }));
  };
  panel.append(empty, listing);
  refreshList();
  if (context.role === "super_admin" || event.owner !== context.actor) return panel;
  const form = node("form", undefined, "material-form");
  const fileLabel = node("label", "材料文件");
  const fileInput = node("input");
  fileInput.type = "file";
  fileInput.required = true;
  fileLabel.append(fileInput);
  const kindLabel = node("label", "类型");
  const select = node("select");
  options(select, [["attachment", "附件"], ["log", "日志"]]);
  kindLabel.append(select);
  const submit = node("button", "上传材料", "primary");
  const message = node("p", "", "meta material-message");
  message.setAttribute("role", "status");
  form.append(fileLabel, kindLabel, submit, message);
  panel.prepend(form);
  form.addEventListener("submit", async e => {
    e.preventDefault();
    const file = fileInput.files[0];
    if (!file || submit.disabled) return;
    message.classList.remove("alert");
    if (!file.size || file.size > 20 * 1024 * 1024) {
      message.textContent = "请选取 1 B 至 20 MiB 的文件。";
      message.classList.add("alert");
      return;
    }
    submit.disabled = true;
    message.textContent = "正在上传…";
    try {
      const query = new URLSearchParams({name: file.name, kind: select.value});
      const response = await fetch(path + "?" + query, {
        method: "POST", headers: {"Content-Type": "application/octet-stream"}, body: file
      });
      if (response.status === 413) throw new Error("文件超过 20 MiB。");
      const updated = await response.json();
      if (!response.ok) throw new Error(response.status === 403 ? "只有当前处理人可以上传材料。" : updated.error);
      onUpload(updated);
      if (!panel.isConnected) return;
      form.reset();
      refreshList();
      message.textContent = "已上传 " + file.name;
    } catch (error) {
      message.classList.add("alert");
      message.textContent = error.message;
    } finally {
      submit.disabled = false;
    }
  });
  return panel;
}

function classificationPanel(event, onSave) {
  const form = node("form");
  const group = node("label", "分组");
  const select = node("select");
  const groups = Object.entries(context.groups);
  if (!Object.hasOwn(context.groups, event.group)) groups.push([event.group, groupLabel(event.group)]);
  options(select, groups);
  select.value = event.group;
  group.append(select);
  form.append(group);

  const tags = node("fieldset", undefined, "classification-tags");
  tags.append(node("legend", "标签"));
  for (const tag of new Set([...(context.tags || []), ...event.tags])) {
    const label = node("label", undefined, "checkbox");
    const checkbox = node("input");
    checkbox.type = "checkbox";
    checkbox.name = "tag";
    checkbox.value = tag;
    checkbox.checked = event.tags.includes(tag);
    label.append(checkbox, document.createTextNode(tag));
    tags.append(label);
  }
  if (tags.children.length > 1) form.append(tags);
  const extra = node("input");
  if (context.tags === null) {
    const label = node("label", "补充标签");
    extra.placeholder = "用英文逗号分隔";
    label.append(extra);
    form.append(label);
  }
  const submit = node("button", "保存分组和标签");
  const message = node("p", "", "meta material-message");
  message.setAttribute("role", "status");
  form.append(submit, message);
  form.addEventListener("submit", async e => {
    e.preventDefault();
    if (submit.disabled) return;
    submit.disabled = true;
    message.classList.remove("alert");
    try {
      const selected = new FormData(form).getAll("tag");
      const additional = extra.value.split(",").map(tag => tag.trim()).filter(Boolean);
      onSave(await api("/events/" + event.id + "/classification", {
        group: select.value, tags: [...new Set([...selected, ...additional])], revision: event.revision
      }));
      if (additional.length) {
        const updated = classificationPanel(event, onSave);
        updated.querySelector(".material-message").textContent = "已保存";
        form.replaceWith(updated);
      } else {
        message.textContent = "已保存";
      }
    } catch (error) {
      message.classList.add("alert");
      message.textContent = error.status === 409 ? "事件已更新，请刷新详情后重试。" : error.message;
    } finally {
      submit.disabled = false;
    }
  });
  return form;
}

function renderEvent(event) {
  const detail = $("detail");
  const summary = node("section", undefined, "panel detail-summary");
  const title = detailHeading(event.title, summary);
  detail.replaceChildren(summary);
  detail.oninput = e => {
    if (e.target.form) e.target.form.dataset.edited = "true";
  };
  document.title = "#" + event.id + " " + event.title + " · IssueTrace Relay";
  const caption = node("div", undefined, "detail-caption");
  caption.append(node("span", "事件 ID #" + event.id, "event-id"), statusBadge(event.status));
  if (Object.values(event.followup).some(Boolean)) caption.append(node("span", "需跟催", "event-followup"));
  if (context.role !== "super_admin" && (event.owner === context.actor ||
      (event.status === "completed" && event.stages.at(-1)?.owner === context.actor))) {
    const download = node("button", "下载处理材料", "download-link");
    download.type = "button";
    download.addEventListener("click", () => downloadFile("/api/v1/events/" + event.id + "/material",
      download, "IssueTrace-Relay-" + event.id + ".zip"));
    caption.append(download);
  }
  summary.prepend(caption);
  const facts = node("dl", undefined, "detail-facts");
  for (const [label, value] of [
    ["分组", groupLabel(event.group)], ["提交人", member(event.reporter)],
    ["当前处理人", event.owner ? member(event.owner) : "—"],
    ["提交时间", timeElement(event.createdAt)], ["结束时间", timeElement(event.completedAt)],
    ["最后更新", timeElement(event.updatedAt)],
    ["标签", event.tags.length ? event.tags.join("、") : "—"],
    ["当前停留", event.status === "completed" ? "—" : formatDwell(event.dwellSeconds)],
    ["累计实际耗时", event.effortMinutes + " 分钟"]
  ]) {
    const fact = node("div");
    const content = node("dd");
    if (label === "最后更新") content.id = "detail-updated";
    if (label === "分组") content.id = "detail-group";
    if (label === "标签") content.id = "detail-tags";
    content.append(value);
    fact.append(node("dt", label), content);
    facts.append(fact);
  }
  summary.append(facts);

  const layout = node("div", undefined, "detail-layout");
  const main = node("div", undefined, "detail-stack detail-main");
  const side = node("div", undefined, "detail-stack detail-side");
  const panel = (column, label, content) => {
    const section = node("section", undefined, "panel");
    section.append(node("h2", label), content);
    column.append(section);
    return section;
  };
  let pipeline = eventPipeline(event);
  panel(main, "事件流程", pipeline);
  panel(main, "事件描述", event.description ? node("p", event.description, "note") : node("p", "暂无描述", "meta"));
  if (event.progress) {
    const label = event.owner && event.currentStageProgress === null ? "此前进展" : "最新进展";
    panel(main, event.latestProgress ? label + " · " + member(event.latestProgress.actor) : label,
      progressText(event.progress));
  }
  if (event.conclusion) panel(main, "事件结论", node("p", event.conclusion, "note"));
  if (event.offer) {
    const offer = node("p", "待 " + member(event.offer.recipient) + " 接手 · 截止 ");
    offer.append(timeElement(event.offer.dueAt));
    panel(side, "接力邀请", offer);
  }
  const controls = available(event);
  if (controls.length) panel(side, "处理事件", actionForm(event, controls));
  const history = node("ol", undefined, "event-timeline");
  let historyPanel;
  const applyUpdate = updated => {
    listReady = false;
    if (!$("list-view").hidden) loadList();
    else ++listSequence;
    if (!main.isConnected || updated.revision < event.revision) return;
    const groupChanged = event.group !== updated.group;
    Object.assign(event, updated);
    $("detail-updated").replaceChildren(timeElement(event.updatedAt));
    $("detail-group").textContent = groupLabel(event.group);
    $("detail-tags").textContent = event.tags.length ? event.tags.join("、") : "—";
    if (groupChanged) {
      const nextPipeline = eventPipeline(event);
      pipeline.replaceWith(nextPipeline);
      pipeline = nextPipeline;
    }
    renderHistory(history, event);
    historyPanel.hidden = !event.history.length;
  };
  if (event.status === "inProgress" && event.owner === context.actor && context.role !== "super_admin")
    panel(main, "Desk 回传", deskReturnPanel(event));
  panel(main, "处理材料", materialPanel(event, applyUpdate));
  if (managesTeam()) panel(side, "编辑分组和标签", classificationPanel(event, applyUpdate));
  historyPanel = panel(main, "处理记录", history);
  historyPanel.hidden = !event.history.length;
  renderHistory(history, event);
  layout.append(main);
  if (side.childElementCount) {
    layout.classList.add("has-sidebar");
    layout.append(side);
  }
  detail.append(layout);
  title.focus();
}

function navigate(hash, state = null) {
  history.pushState(state, "", hash);
  showRoute();
}

function clearIssuedToken() {
  $("issued-token").value = "";
  $("issued-credential").hidden = true;
}

function adminButton(text, handler) {
  const button = node("button", text);
  button.type = "button";
  button.addEventListener("click", handler);
  return button;
}

async function loadAdmin() {
  try {
    const data = await api("/admin");
    if ($("admin-view").hidden) return;
    $("admin-members").replaceChildren(...data.members.map(person => {
      const row = node("li");
      const role = person.automation ? "团队助手" : person.role === "admin" ? "管理员" : "用户";
      row.append(node("span", person.label + " · " + person.id + " · " + role));
      if (context.role === "super_admin" || person.id !== context.actor) {
        row.append(adminButton("重置密钥", () => {
          if (confirm("重置「" + person.label + "」的访问密钥？旧密钥将立即失效。")) {
            manage({type: "rotateToken", id: person.id});
          }
        }));
      }
      return row;
    }));
    $("admin-groups").replaceChildren(...Object.entries(data.groups).map(([id, label]) => {
      const row = node("li");
      const form = node("form", undefined, "admin-form");
      const name = node("label", id);
      const input = node("input");
      input.value = label;
      input.required = true;
      input.maxLength = 512;
      const archived = data.archivedGroups.includes(id);
      const submit = node("button", "保存名称");
      name.append(input);
      form.append(name, submit);
      form.addEventListener("submit", event => {
        event.preventDefault();
        manage({type: "saveGroup", id, label: input.value.trim(), edit: true});
      });
      row.append(form, adminButton(archived ? "恢复分组" : "归档分组", () => {
        manage({type: archived ? "restoreGroup" : "archiveGroup", id});
      }), adminButton("删除分组", () => {
        if (confirm("删除分组「" + label + "」？分组内的事件需要先改组。"))
          manage({type: "deleteGroup", id});
      }));
      return row;
    }));
    $("tag-mode").hidden = data.tags !== null;
    $("admin-tags").replaceChildren(...(data.tags || []).map(tag => {
      const row = node("li");
      row.append(node("span", tag), adminButton("删除标签", () => {
        if (confirm("从候选列表删除「" + tag + "」？已有事件上的标签会保留。"))
          manage({type: "removeTag", tag});
      }));
      return row;
    }));
  } catch (error) {
    if (!$("admin-view").hidden) announce(error.message, true);
  }
}

async function manage(command, form) {
  if (adminBusy) return;
  adminBusy = true;
  $("admin-controls").disabled = true;
  try {
    const result = await api("/admin", command);
    listReady = false;
    ++listSequence;
    form?.reset();
    if (!$("admin-view").hidden && result.token) {
      $("issued-token").value = result.token;
      $("issued-label").textContent = result.member + " 的访问密钥（仅此处显示）";
      $("issued-credential").hidden = false;
    }
    setContext(await api("/context"));
    if (!$("admin-view").hidden) {
      announce("已保存");
      await loadAdmin();
    } else if (!$("list-view").hidden) {
      await loadList();
    }
  } catch (error) {
    if (!$("admin-view").hidden) announce(command.type === "deleteGroup" && error.status === 409
      ? "该分组仍有事件，请先在事件详情中改组，或使用归档。" : error.message, true);
  } finally {
    $("admin-controls").disabled = false;
    if (!$("admin-view").hidden && !$("issued-credential").hidden &&
        (command.type === "addMember" || command.type === "rotateToken")) {
      $("copy-token").focus();
    }
    adminBusy = false;
  }
}

for (const [id, type] of [["add-member", "addMember"], ["add-group", "saveGroup"], ["add-tag", "addTag"]]) {
  $(id).addEventListener("submit", event => {
    event.preventDefault();
    const form = event.currentTarget;
    const values = Object.fromEntries([...new FormData(form)].map(([key, value]) => [key, value.trim()]));
    manage({type, ...values}, form);
  });
}
$("hide-token").addEventListener("click", () => {
  clearIssuedToken();
  $("add-member").elements.id.focus();
});
$("copy-token").addEventListener("click", async () => {
  const input = $("issued-token");
  try {
    await navigator.clipboard.writeText(input.value);
    announce("密钥已复制");
  } catch {
    input.focus();
    input.select();
    announce("已选中密钥，可手动复制");
  }
});

async function showRoute() {
  if (!context) return;
  const sequence = ++detailSequence;
  const id = /^#\/events\/([1-9]\d*)$/.exec(location.hash)?.[1];
  const wantsAdmin = location.hash === "#/admin";
  const admin = wantsAdmin && managesTeam();
  if ((id || admin) && !$("list-view").hidden) listScroll = scrollY;
  visibleEvent = id;
  $("list-view").hidden = Boolean(id) || admin;
  $("detail-view").hidden = !id;
  $("admin-view").hidden = !admin;
  announce("");
  if (admin) {
    document.title = "团队管理 · IssueTrace Relay";
    $("admin-heading").focus();
    scrollTo(0, 0);
    await loadAdmin();
    return;
  }
  clearIssuedToken();
  if (!id) {
    if (wantsAdmin) {
      history.replaceState(null, "", "#/");
      announce("此页面仅管理员可访问。", true);
    }
    document.title = "IssueTrace Relay";
    if (!listReady) await loadList();
    if (sequence !== detailSequence) return;
    const link = lastOpenedEvent && $("events").querySelector('[data-event="' + lastOpenedEvent + '"] .event-title');
    (link || $("workspace-title")).focus({preventScroll: true});
    scrollTo(0, listScroll);
    return;
  }
  lastOpenedEvent = id;
  document.title = "事件详情 · IssueTrace Relay";
  detailHeading("事件详情").focus({preventScroll: true});
  const loading = node("p", "正在加载事件…", "meta");
  loading.setAttribute("role", "status");
  $("detail").append(loading);
  scrollTo(0, 0);
  try {
    const [event, currentContext] = await Promise.all([api("/events/" + id), api("/context")]);
    if (sequence !== detailSequence) return;
    setContext(currentContext);
    renderEvent(event);
  } catch (error) {
    if (sequence !== detailSequence) return;
    loading.textContent = error.status === 404 ? "找不到此事件。" : error.message;
    loading.className = "alert";
  }
}

history.scrollRestoration = "manual";
window.addEventListener("hashchange", showRoute);
$("back-to-list").addEventListener("click", event => {
  if (!plainClick(event)) return;
  event.preventDefault();
  if (history.state?.fromList) history.back();
  else navigate("#/");
});
$("open-admin").addEventListener("click", event => {
  if (!plainClick(event)) return;
  event.preventDefault();
  if ($("admin-view").hidden) navigate("#/admin");
});

$("login-form").addEventListener("submit", async event => {
  event.preventDefault();
  const button = $("login-form").querySelector("button");
  button.disabled = true;
  let sessionCreated = false;
  try {
    await api("/session", {}, $("token").value.trim());
    sessionCreated = true;
    $("token").value = "";
    await enterWorkspace(await api("/context"));
  } catch (error) {
    announce(error.status === 401
      ? sessionCreated ? "浏览器未接受登录会话，请确认已允许 Cookie，并从同一地址打开 Relay。" : "访问令牌无效。"
      : error.message, true);
  } finally {
    button.disabled = false;
  }
});

async function enterWorkspace(data) {
  setContext(data);
  const roleLabel = context.role === "super_admin" ? " · 超级管理员" : managesTeam() ? " · 管理员" : "";
  $("identity").textContent = (context.actorLabel || member(context.actor)) + roleLabel;
  $("login").hidden = true;
  $("logout").hidden = false;
  $("open-admin").hidden = !managesTeam();
  $("open-submit").hidden = context.role === "super_admin";
  $("workspace").hidden = false;
  await showRoute();
}

$("logout").addEventListener("click", async () => {
  const button = $("logout");
  button.disabled = true;
  try {
    await api("/session/logout", {});
    location.reload();
  } catch (error) {
    announce(error.message, true);
    button.disabled = false;
  }
});
$("list-filters").addEventListener("submit", event => {
  event.preventDefault();
  loadList();
});
$("list-filters").addEventListener("reset", () => setTimeout(() => {
  announce("");
  loadList();
}));
$("list-filters").addEventListener("change", event => {
  if (event.target.type !== "search") loadList();
});
for (const id of ["title-filter", "tag-filter"]) {
  $(id).addEventListener("input", event => {
    if (event.isComposing) return;
    clearTimeout(filterTimer);
    ++listSequence;
    $("more").disabled = true;
    filterTimer = setTimeout(() => loadList(), 260);
  });
}
$("more").addEventListener("click", () => loadList(true));

(async () => {
  try {
    await enterWorkspace(await api("/context"));
  } catch (error) {
    $("login").hidden = false;
    if (error.status !== 401) announce(error.message, true);
  }
})();
$("open-submit").addEventListener("click", async () => {
  const button = $("open-submit");
  button.disabled = true;
  const form = $("submit-form");
  try {
    setContext(await api("/context"));
    if ($("list-view").hidden) return;
    options(form.elements.group, Object.entries(context.groups));
    if (Object.hasOwn(context.groups, $("group-filter").value)) form.elements.group.value = $("group-filter").value;
    const managed = context.tags !== null;
    $("freeform-tags").hidden = managed;
    form.elements.tags.disabled = managed;
    $("tag-options").replaceChildren(...(context.tags || []).map(tag => {
      const label = node("label", undefined, "checkbox");
      const input = node("input");
      input.type = "checkbox";
      input.name = "managedTag";
      input.value = tag;
      label.append(input, document.createTextNode(tag));
      return label;
    }));
    $("managed-tags").hidden = !context.tags?.length;
    $("submit-error").textContent = "";
    $("submit-dialog").showModal();
  } catch (error) {
    announce(error.message, true);
  } finally {
    button.disabled = false;
  }
});
$("close-submit").addEventListener("click", () => $("submit-dialog").close());
$("submit-form").addEventListener("submit", async event => {
  event.preventDefault();
  const button = event.submitter;
  const formData = new FormData(event.currentTarget);
  const data = Object.fromEntries(formData);
  data.tags = formData.has("tags")
    ? data.tags.split(",").map(tag => tag.trim()).filter(Boolean)
    : formData.getAll("managedTag");
  delete data.managedTag;
  button.disabled = true;
  $("submit-error").textContent = "";
  try {
    const created = await api("/events", data);
    $("submit-form").reset();
    $("submit-dialog").close();
    listReady = false;
    ++listSequence;
    navigate("#/events/" + created.id, {fromList: true});
    announce("事件已提交");
  } catch (error) {
    $("submit-error").textContent = error.message;
  } finally {
    button.disabled = false;
  }
});
