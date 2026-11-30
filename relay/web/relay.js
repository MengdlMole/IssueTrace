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
  return: ["退回分组待认领", "group", "分组"],
  complete: ["结案", "text", "结论"]
};
let token = "";
let context;
let visibleEvent;
let lastOpenedEvent;
let listScroll = 0;
let listReady = false;
let nextBefore;
let listSequence = 0;
let detailSequence = 0;
let adminBusy = false;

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

function groupLabel(id) {
  return Object.hasOwn(context.groupLabels, id) ? context.groupLabels[id] : id;
}

function setContext(data) {
  context = data;
  const filter = $("group-filter");
  const previous = filter.value;
  options(filter, [["", "全部分组"], ...Object.entries(context.groupLabels)]);
  if (Object.hasOwn(context.groupLabels, previous)) filter.value = previous;
}

function plainClick(event) {
  return event.button === 0 && !event.ctrlKey && !event.metaKey && !event.shiftKey && !event.altKey;
}

function eventRow(event) {
  const row = node("tr");
  row.dataset.event = event.id;
  const link = node("a", undefined, "event-title");
  link.href = "#/events/" + event.id;
  row.addEventListener("click", click => {
    if (!plainClick(click)) return;
    click.preventDefault();
    navigate(link.hash, {fromList: true});
  });
  const heading = node("th");
  heading.scope = "row";
  link.title = event.title;
  link.append(node("span", event.title, "cell-text event-name"));
  if (event.tags.length) {
    const tags = node("span", event.tags.join(" · "), "cell-text event-tags");
    tags.title = event.tags.join("、");
    link.append(tags);
  }
  heading.append(link);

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
  row.append(heading, status, cell(groupLabel(event.group), "event-group"),
    cell(event.owner ? member(event.owner) : "—", "event-owner"), cell(dwell, "event-dwell"));
  return row;
}

async function loadList(append = false) {
  const sequence = ++listSequence;
  const query = new URLSearchParams();
  if ($("status-filter").value) query.set("status", $("status-filter").value);
  if ($("group-filter").value) query.set("group", $("group-filter").value);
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

function detailHeading(text) {
  const title = node("h1", text);
  title.id = "detail-heading";
  title.tabIndex = -1;
  $("detail").replaceChildren(title);
  return title;
}

function renderEvent(event) {
  const detail = $("detail");
  const title = detailHeading(event.title);
  document.title = event.title + " · IssueTrace Relay";
  detail.append(node("p", [
    "#" + event.id, statusLabels[event.status], "分组 " + groupLabel(event.group), "提交人 " + member(event.reporter),
    event.owner && "处理人 " + member(event.owner), ...event.tags
  ].filter(Boolean).join(" · "), "meta"));
  detail.append(node("p", "当前停留 " + minutes(event.dwellSeconds) + " 分钟 · 累计实际耗时 " + event.effortMinutes + " 分钟"));
  if (event.description) detail.append(node("h2", "事件描述"), node("p", event.description, "note"));
  if (event.offer) detail.append(node("p", "待 " + member(event.offer.recipient) + " 接手，期限 " + formatTime(event.offer.dueAt)));
  if (event.conclusion) detail.append(node("h2", "结论"), node("p", event.conclusion, "note"));
  const controls = available(event);
  if (controls.length) detail.append(node("h2", "处理事件"), actionForm(event, controls));
  if (event.stages.length) {
    const stages = node("ol", undefined, "history");
    for (const stage of event.stages) {
      stages.append(node("li", member(stage.owner) + " · " + formatTime(stage.startedAt) + " → "
        + (stage.endedAt ? formatTime(stage.endedAt) : "处理中") + " · 实际 " + stage.effortMinutes + " 分钟"));
    }
    detail.append(node("h2", "处理阶段"), stages);
  }
  if (event.history.length) {
    const history = node("ol", undefined, "history");
    for (const entry of event.history.toReversed()) {
      history.append(node("li", formatTime(entry.at) + " · " + member(entry.actor) + " · "
        + (actions[entry.type]?.[0] || entry.type) + (entry.text ? "\n" + entry.text : ""), "note"));
    }
    detail.append(node("h2", "处理记录"), history);
  }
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
      if (person.id !== context.actor) {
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
      }));
      return row;
    }));
    $("tag-mode").hidden = data.tags !== null;
    $("admin-tags").replaceChildren(...(data.tags || []).map(tag => {
      const row = node("li");
      row.append(node("span", tag), adminButton("停用", () => manage({type: "removeTag", tag})));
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
    if (!$("admin-view").hidden) announce(error.message, true);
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
  const admin = wantsAdmin && context.role === "admin";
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
  token = $("token").value.trim();
  try {
    setContext(await api("/context"));
    $("token").value = "";
    $("identity").textContent = member(context.actor);
    $("login").hidden = true;
    $("logout").hidden = false;
    $("open-admin").hidden = context.role !== "admin";
    $("workspace").hidden = false;
    await showRoute();
  } catch (error) {
    token = "";
    announce(error.message, true);
  } finally {
    button.disabled = false;
  }
});
$("logout").addEventListener("click", () => location.reload());
$("status-filter").addEventListener("change", () => loadList());
$("group-filter").addEventListener("change", () => loadList());
$("followup-filter").addEventListener("change", () => loadList());
$("more").addEventListener("click", () => loadList(true));
$("open-submit").addEventListener("click", async () => {
  const button = $("open-submit");
  button.disabled = true;
  const form = $("submit-form");
  try {
    setContext(await api("/context"));
    if ($("list-view").hidden) return;
    options(form.elements.group, Object.entries(context.groups));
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
