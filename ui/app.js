"use strict";
const $ = id => document.getElementById(id);
let state, editing, busy = false, refreshTask;
const errors = {
  missing_app: "请填写本机 ChatGPT.exe 的完整路径。",
  invalid_name: "请输入有效的实例名称。", duplicate_name: "此实例名称已被使用。",
  directory_unavailable: "无法分配独立目录，请检查 USERPROFILE 是否为可访问的真实目录。",
  directory_changed: "建议目录已被占用。请关闭弹窗，刷新后重试。",
  profile_mismatch: "此实例的两个数据目录不一致，已阻止启动。",
  profile_redirected: "数据路径经过目录联接或符号链接，已阻止启动。请保留原数据，改用真实目录或新建实例。",
  profile_unavailable: "无法核实数据目录，已阻止启动。请检查路径及访问权限。",
  duplicate_data_dir: "另一个实例正在使用同一数据目录，请检查配置。",
  select_node: "请选择有效节点。", permission_denied: "请检查插件权限，并在 Ghost 中授权所选节点。",
  target_running: "实例正在运行，请先停止。", target_not_found: "实例已不存在，请刷新。",
  launch_failed: "启动失败，请在 Ghost 日志中查看原因。", user_denied: "已取消启动。",
  approval_timeout: "启动确认已超时，请重试。", rate_limited: "操作过于频繁，请稍后重试。",
  host_unavailable: "无法连接 Ghost。请检查宿主状态，刷新后再试。",
  upstream_not_found: "节点已不存在，请重新选择。", target_changed: "配置有变化，请刷新后重试。"
};
async function call(body) {
  const response = await fetch("./api", {method:"POST",headers:{"Content-Type":"application/json","X-ChatGPT-Launcher":"1"},body:JSON.stringify(body)});
  const result = await response.json();
  if (!response.ok || result.status !== "ok") throw new Error(errors[result.error] || "Ghost 返回错误（" + (result.error || response.status) + "）。");
  return result;
}
function message(text, error=false) {
  $("notice").className = error ? "error" : "";
  $("notice").textContent = text;
}
function reason(e) { return e instanceof TypeError ? errors.host_unavailable : e.message; }
function nodeName(id) {
  if (id === "direct") return "直连";
  return state.nodes.find(n => n.id === id)?.name || id;
}
function element(tag, text, cls="") {
  const e = document.createElement(tag);
  e.textContent = text;
  e.className = cls;
  return e;
}
function button(text, fn, cls="") {
  const b=element("button",text,cls);
  b.onclick=fn;
  b.disabled=busy;
  return b;
}
function render() {
  $("refresh").disabled=busy;
  $("add").disabled=busy || !state;
  $("first").disabled=busy;
  if (!state) return;
  const {profiles,appPath}=state;
  const running=profiles.filter(p=>p.running).length;
  $("summary").textContent=profiles.length+" 个实例 · "+running+" 个运行中";
  $("detect").textContent=appPath ? "已定位 ChatGPT.exe · 查看安装路径" : "未自动找到 ChatGPT.exe，请在新建时填写路径";
  $("path").textContent=appPath || "支持本机已安装的 ChatGPT 桌面应用。";
  $("batch").disabled=busy || !profiles.some(p=>!p.running && p.isolated);
  $("empty").hidden=!!profiles.length;
  $("list").replaceChildren();
  for (const p of profiles) {
    const row=element("article","","row"), identity=element("div","","identity");
    const info=element("div","","info"), actions=element("div","","actions");
    const avatar=element("div",(Array.from(p.name)[0] || "G").toUpperCase(),"avatar");
    const detail=element("p",nodeName(p.proxyNodeId)+"  ·  "+(p.dataDir.split(/[\\/]/).pop() || "目录异常"));
    detail.title=p.dataDir;
    info.append(element("strong",p.name),element("span",p.running?"运行中":"已停止",p.running?"badge live":"badge"),detail);
    const warning=errors[p.profileError] || errors.profile_mismatch;
    if (!p.isolated && !p.running) info.append(element("p",warning,"profile-warning"));
    identity.append(avatar,info);
    if (!p.running) {
      const start=button("启动",()=>launch([p]),"primary");
      start.disabled=busy || !p.isolated;
      if (!p.isolated) start.title=warning;
      actions.append(button("移除",()=>confirmAction(p,"remove"),"quiet"),button("编辑",()=>openEditor(p)),start);
    } else actions.append(button("停止",()=>confirmAction(p,"stop"),"danger"));
    row.append(identity,actions);
    $("list").append(row);
  }
}
async function refresh(manual=false) {
  if (busy || refreshTask || $("edit").open || $("confirm").open) return;
  refreshTask=call({action:"list"});
  try {
    const next=await refreshTask;
    if (busy) return;
    const changed=JSON.stringify(next)!==JSON.stringify(state);
    if (manual || !state || $("notice").dataset.sync) message("");
    delete $("notice").dataset.sync;
    state=next;
    if (changed) render();
  } catch(e) {
    if(!busy){message(reason(e),true);$("notice").dataset.sync="1";}
  } finally {refreshTask=null;}
}
async function run(task) {
  if (busy) return;
  busy=true;
  delete $("notice").dataset.sync;
  render();
  for (const el of $("form").elements) el.disabled=true;
  try {
    await task();
  } catch(e) {
    if ($("edit").open) $("form-error").textContent=reason(e);
    else message(reason(e),true);
  } finally {
    try {state=await call({action:"list"});} catch(e) {message(reason(e),true);}
    busy=false;
    for (const el of $("form").elements) el.disabled=false;
    render();
  }
}
function openEditor(profile) {
  editing=profile;
  $("title").textContent=profile?"编辑实例":"新建实例";
  $("save").textContent=profile?"保存":"创建实例";
  $("manual").hidden=!!profile || !!state.appPath;
  $("exe").required=!$("manual").hidden;
  $("exe").value=state.appPath;
  $("dir").textContent=profile?.dataDir || state.suggested || errors.directory_unavailable;
  $("name").value=profile?.name ?? ("ChatGPT "+(state.suggested.match(/Account(\d+)$/)?.[1] || ""));
  const node=$("node");
  node.replaceChildren(new Option("请选择网络节点",""), new Option("直连","direct"));
  for(const n of state.nodes) node.add(new Option(n.name||n.id,n.id));
  node.value=profile?.proxyNodeId ?? (state.nodes.length===1 ? state.nodes[0].id : "");
  $("form-error").textContent="";
  $("edit").showModal();
  $("name").select();
}
function launch(profiles) {
  run(async()=>{
    const failed=[];
    let total=0;
    for(const p of profiles) {
      message("正在启动「"+p.name+"」，请留意 Ghost 的启动确认。");
      try {await call({action:"launch",targetId:p.targetId});total++;}
      catch(e){failed.push(p.name+" · "+reason(e));}
    }
    message((total?"已提交 "+total+" 个启动请求。 ":"")+failed.join(" / "),!!failed.length);
  });
}
function confirmAction(p,action) {
  const remove=action==="remove";
  const label=remove?"移除":"停止";
  $("confirm-title").textContent=label+"「"+p.name+"」？";
  $("confirm-copy").textContent=remove?"仅移除 Ghost 中的实例配置，保留本地数据目录。":"Ghost 将结束此实例及其子进程，请先保存工作。";
  $("continue").textContent=label;
  $("continue").onclick=()=>{
    $("confirm").close();
    run(async()=>{await call({action,targetId:p.targetId});message("已"+label+"「"+p.name+"」。");});
  };
  $("confirm").showModal();
}
$("form").onsubmit=e=>{
  e.preventDefault();
  const name=$("name").value.trim();
  const body={action:editing?"update":"create",name,proxyNodeId:$("node").value};
  if (editing) body.targetId=editing.targetId;
  else {body.appPath=$("exe").value.trim();body.dataDir=state.suggested;}
  $("form-error").textContent="";
  run(async()=>{
    await call(body);
    $("edit").close();
    message((editing?"已更新":"已创建")+"「"+name+"」。");
  });
};
$("edit").oncancel=e=>{if(busy)e.preventDefault();};
$("cancel").onclick=()=>$("edit").close();
$("back").onclick=()=>$("confirm").close();
$("add").onclick=$("first").onclick=()=>openEditor(null);
$("batch").onclick=()=>launch(state.profiles.filter(p=>!p.running && p.isolated));
$("refresh").onclick=()=>refresh(true);
document.addEventListener("visibilitychange",()=>{if(!document.hidden)refresh();});
setInterval(()=>{if(!document.hidden)refresh();},5000);
refresh();
