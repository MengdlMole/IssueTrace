"use strict";

const $ = id => document.getElementById(id);
const statusLabels = {queued: "待认领", inProgress: "处理中", completed: "已结案"};
const actions = {
  claim: ["认领", "checkpointMinutes", "下次更新期限（分钟）", 120],
  propose: ["邀请接手", "recipient", "接手人"],
  accept: ["接受接力", "checkpointMinutes", "下次更新期限（分钟）", 120],
  cancelOffer: ["取消邀请"],
  progress: ["记录进展", "text", "进展"],
  checkpoint: ["调整下次更新期限", "checkpointMinutes", "距现在（分钟）", 120],
  effort: ["填写该阶段实际耗时", "minutes", "总分钟数", 0],
  return: ["退回队列", "queue", "队列"],
  complete: ["结案", "text", "结论"]
};
let token = "";
let context;
let selected;
let nextBefore;
let listSequence = 0;
let detailSequence = 0;

function node(tag, text, className) {
  const item = document.createElement(tag);
  if (text !== undefined) item.textContent = text;
  if (className) item.className = className;
  return item;
}

function announce(text, error = false) {
  $("notice").textContent = text;
  $("notice").classList.toggle("alert", error);
}

async function api(path, body) {
  const headers = {Authorization: "Bearer " + token};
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
  return context.members.find(item => item.id === id)?.label || id;
}

function markSelected(id) {
  for (const row of $("events").rows) {
    const current = Number(row.dataset.event) === id;
    row.classList.toggle("is-current", current);
    row.querySelector("button").setAttribute("aria-current", String(current));
  }
}

function eventRow(event) {
  const row = node("tr");
  row.dataset.event = event.id;
  row.addEventListener("click", () => openEvent(event.id, true));
  const heading = node("th");
  heading.scope = "row";
  const button = node("button", undefined, "event-title");
  button.type = "button";
  button.setAttribute("aria-controls", "detail");
  button.title = event.title;
  button.append(node("span", event.title, "cell-text event-name"));
  if (event.tags.length) {
    const tags = node("span", event.tags.join(" · "), "cell-text event-tags");
    tags.title = event.tags.join("、");
    button.append(tags);
  }
  heading.append(button);

  const status = node("td", undefined, "event-status");
  const statusLine = node("span", undefined, "status-line");
  statusLine.append(node("span", statusLabels[event.status]));
  if (Object.values(event.followup).some(Boolean)) {
    statusLine.append(node("span", "跟催", "event-followup"));
  }
  status.append(statusLine);

  const cell = (text, className) => {
    const column = node("td", undefined, className);
    const value = node("span", text, "cell-text");
    value.title = text;
    column.append(value);
    return column;
  };
  const dwell = event.status === "completed" ? "—" : formatDwell(event.dwellSeconds);
  row.append(heading, status, cell(event.queue, "event-queue"),
    cell(event.owner ? member(event.owner) : "—", "event-owner"), cell(dwell, "event-dwell"));
  return row;
}

async function loadList(append = false) {
  const sequence = ++listSequence;
  const query = new URLSearchParams();
  if ($("status-filter").value) query.set("status", $("status-filter").value);
  if ($("followup-filter").checked) query.set("followup", "1");
  if (append && nextBefore) query.set("before", nextBefore);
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
    nextBefore = result.nextBefore;
    $("more").hidden = !nextBefore;
    $("list-empty").hidden = list.rows.length > 0;
    markSelected(selected);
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
const minutes = seconds => Math.floor(seconds / 60);

function formatDwell(seconds) {
  const elapsed = minutes(seconds);
  if (elapsed >= 1440) return Math.floor(elapsed / 1440) + " 天";
  if (elapsed >= 60) return Math.floor(elapsed / 60) + " 小时";
  return elapsed ? elapsed + " 分钟" : "刚刚";
}

function available(event) {
  if (event.status === "completed") return [];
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
    if (name === "recipient" || name === "queue") {
      const control = field(name, title, node("select"));
      options(control, name === "recipient"
        ? context.members.filter(item => item.id !== context.actor && !(context.automation && item.automation))
          .map(item => [item.id, item.label])
        : Object.entries(context.queues));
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
      if (selected === event.id) renderEvent(updated, true);
      announce("已保存");
      await loadList();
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

function renderEvent(event, focus) {
  const detail = $("detail");
  const title = node("h2", event.title);
  title.tabIndex = -1;
  detail.replaceChildren(title, node("p", [
    "#" + event.id, statusLabels[event.status], event.queue, "提交人 " + member(event.reporter),
    event.owner && "处理人 " + member(event.owner), ...event.tags
  ].filter(Boolean).join(" · "), "meta"));
  detail.append(node("p", "当前停留 " + minutes(event.dwellSeconds) + " 分钟 · 累计实际耗时 " + event.effortMinutes + " 分钟"));
  if (event.description) detail.append(node("h3", "事件描述"), node("p", event.description, "note"));
  if (event.offer) detail.append(node("p", "待 " + member(event.offer.recipient) + " 接手，期限 " + formatTime(event.offer.dueAt)));
  if (event.conclusion) detail.append(node("h3", "结论"), node("p", event.conclusion, "note"));
  const controls = available(event);
  if (controls.length) detail.append(node("h3", "处理事件"), actionForm(event, controls));
  if (event.stages.length) {
    const stages = node("ol", undefined, "history");
    for (const stage of event.stages) {
      stages.append(node("li", member(stage.owner) + " · " + formatTime(stage.startedAt) + " → "
        + (stage.endedAt ? formatTime(stage.endedAt) : "处理中") + " · 实际 " + stage.effortMinutes + " 分钟"));
    }
    detail.append(node("h3", "处理阶段"), stages);
  }
  if (event.history.length) {
    const history = node("ol", undefined, "history");
    for (const entry of event.history.toReversed()) {
      history.append(node("li", formatTime(entry.at) + " · " + member(entry.actor) + " · "
        + (actions[entry.type]?.[0] || entry.type) + (entry.text ? "\n" + entry.text : ""), "note"));
    }
    detail.append(node("h3", "处理记录"), history);
  }
  if (focus) title.focus();
}

async function openEvent(id, focus) {
  const sequence = ++detailSequence;
  try {
    const event = await api("/events/" + id);
    if (sequence !== detailSequence) return;
    selected = event.id;
    markSelected(selected);
    renderEvent(event, focus);
  } catch (error) {
    if (sequence === detailSequence) announce(error.message, true);
  }
}

$("login-form").addEventListener("submit", async event => {
  event.preventDefault();
  const button = $("login-form").querySelector("button");
  button.disabled = true;
  token = $("token").value.trim();
  try {
    context = await api("/context");
    $("token").value = "";
    $("identity").textContent = member(context.actor);
    $("login").hidden = true;
    $("logout").hidden = false;
    $("workspace").hidden = false;
    announce("");
    $("open-submit").focus();
    await loadList();
  } catch (error) {
    token = "";
    announce(error.message, true);
  } finally {
    button.disabled = false;
  }
});
$("logout").addEventListener("click", () => location.reload());
$("status-filter").addEventListener("change", () => loadList());
$("followup-filter").addEventListener("change", () => loadList());
$("more").addEventListener("click", () => loadList(true));
$("open-submit").addEventListener("click", () => {
  const form = $("submit-form");
  options(form.elements.queue, Object.entries(context.queues));
  $("submit-error").textContent = "";
  $("submit-dialog").showModal();
});
$("close-submit").addEventListener("click", () => $("submit-dialog").close());
$("submit-form").addEventListener("submit", async event => {
  event.preventDefault();
  const button = event.submitter;
  const data = Object.fromEntries(new FormData(event.currentTarget));
  data.tags = data.tags.split(",").map(tag => tag.trim()).filter(Boolean);
  button.disabled = true;
  $("submit-error").textContent = "";
  try {
    const created = await api("/events", data);
    $("submit-form").reset();
    $("submit-dialog").close();
    $("status-filter").value = "";
    $("followup-filter").checked = false;
    announce("事件已提交");
    await Promise.all([loadList(), openEvent(created.id, true)]);
  } catch (error) {
    $("submit-error").textContent = error.message;
  } finally {
    button.disabled = false;
  }
});
