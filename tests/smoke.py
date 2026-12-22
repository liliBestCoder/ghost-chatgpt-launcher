"""Windows integration test. Uses temporary profiles and a local, synthetic Ghost API."""
import ctypes as ct
from ctypes import wintypes as wt
import http.server
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import urllib.request
import uuid
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import gpkg

kernel = ct.WinDLL("kernel32", use_last_error=True)
kernel.CreateEventW.argtypes = [wt.LPVOID, wt.BOOL, wt.BOOL, wt.LPCWSTR]
kernel.CreateEventW.restype = wt.HANDLE
kernel.SetEvent.argtypes = [wt.HANDLE]
kernel.CloseHandle.argtypes = [wt.HANDLE]
TOKEN = uuid.uuid4().hex
profiles = {}
calls = []


class Host(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, data):
        body = json.dumps(data, ensure_ascii=False).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        assert self.headers["X-Ghost-Plugin-Token"] == TOKEN
        if self.path == "/api/plugin/v1/targets/list":
            return self.reply(dict(status="ok", targets=list(profiles.values())))
        assert self.path == "/api/plugin/v1/upstream/list", self.path
        self.reply(dict(status="ok", nodes=[dict(id="test", name="测试节点", auth={"username":"REDACT-ME"})]))

    def do_POST(self):
        assert self.headers["X-Ghost-Plugin-Token"] == TOKEN
        assert self.path.startswith("/api/plugin/v1/targets/")
        action = self.path.rsplit("/", 1)[1]
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        calls.append((action, body))
        if action == "create":
            assert set(body) == {"exePath","args","env","name","dnsMode","proxyNodeId"}
            assert Path(body["exePath"]).name.lower() == "chatgpt.exe"
            assert body["env"] == {"CODEX_HOME":body["args"][0].split("=",1)[1]}
            assert len(body["args"]) == 1
            key = uuid.uuid4().hex
            profiles[key] = dict(targetId=key, name=body["name"], status="stopped",
                args=subprocess.list2cmdline(body["args"]), env=body["env"], proxyNodeId=body["proxyNodeId"])
            return self.reply(dict(status="ok",targetId=key))
        key = body["targetId"]
        if action == "update":
            assert set(body) == {"targetId","name","proxyNodeId","dnsMode"}
            profiles[key].update(body)
        else:
            assert set(body) == {"targetId"}
            if action == "remove":
                del profiles[key]
            else:
                assert action in ("launch","stop")
                profiles[key]["status"] = "running" if action == "launch" else "stopped"
        self.reply(dict(status="ok"))


def ui_test(url):
    from playwright.sync_api import sync_playwright, expect
    with sync_playwright() as pw:
        browser = pw.chromium.launch(channel="chrome", headless=True)
        page = browser.new_page(viewport={"width":785,"height":540},locale="zh-CN")
        failures = []
        page.on("pageerror", lambda exc: failures.append(str(exc)))
        page.goto(url)
        assert page.locator("img.brand").evaluate("el => el.complete && el.naturalWidth > 0")
        expect(page.locator(".row")).to_have_count(2)
        page.locator("#add").click()
        page.locator("#name").fill("账号 三")
        page.locator("#save").click()
        expect(page.locator(".row")).to_have_count(3)
        page.locator("#batch").click()
        expect(page.locator(".live")).to_have_count(3)
        page.locator(".row").first.get_by_text("停止",exact=True).click()
        page.locator("#continue").click()
        expect(page.locator(".live")).to_have_count(2)
        page.locator(".row").first.get_by_text("编辑",exact=True).click()
        page.locator("#name").fill("设计组")
        page.locator("#node").select_option("direct")
        page.locator("#save").click()
        expect(page.locator(".row").first).to_contain_text("设计组")
        page.screenshot(path=str(ROOT / "build" / "panel.png"))
        page.set_viewport_size({"width":340,"height":580})
        page.emulate_media(color_scheme="dark")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        page.screenshot(path=str(ROOT / "build" / "compact.png"),full_page=True)
        page.locator(".row").first.get_by_text("移除",exact=True).click()
        page.locator("#continue").click()
        expect(page.locator(".row")).to_have_count(2)
        assert not failures, failures
        browser.close()


def exercise(url, appdata):
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    def post(action, **kw):
        req = urllib.request.Request(url+"api", data=json.dumps(dict(action=action,**kw)).encode(),
            headers={"Content-Type":"application/json","X-ChatGPT-Launcher":"1","Origin":url.rsplit("/",2)[0]})
        raw=opener.open(req, timeout=10).read()
        assert TOKEN.encode() not in raw and b"REDACT-ME" not in raw
        return json.loads(raw)
    state = post("list")
    print("Detected:", state.get("appPath"), "suggested:", state.get("suggested"),flush=True)
    assert state["status"]=="ok" and state["profiles"]==[]
    assert Path(state["appPath"]).is_file(), state
    assert Path(state["suggested"])==appdata / "Codex-Account5", state
    def create(name, folder):
        return post("create",name=name,dataDir=str(folder),proxyNodeId="test")
    first=create("工作账号",state["suggested"])["targetId"]
    assert create("重复",state["suggested"])["error"]=="directory_changed"
    second=create("个人账号",appdata / "Codex-Account6")["targetId"]
    assert create("工作账号",appdata / "Codex-Account7")["error"]=="duplicate_name"
    assert post("update",targetId=second,name="工作账号",proxyNodeId="direct")["error"]=="duplicate_name"
    assert post("launch",targetId="another-plugin")["error"]=="target_not_found"
    assert len(calls)==2
    backup = profiles[second]
    profiles[second] = dict(backup, args=profiles[first]["args"], env=profiles[first]["env"])
    assert post("launch",targetId=first)["error"]=="duplicate_data_dir"
    profiles[second] = backup
    old = profiles[first]["env"]["CODEX_HOME"]
    profiles[first]["env"]["CODEX_HOME"]="C:\\other"
    assert post("launch",targetId=first)["error"]=="profile_mismatch"
    profiles[first]["env"]["CODEX_HOME"]=old
    assert post("launch",targetId=first)["status"]=="ok"
    assert post("remove",targetId=first)["error"]=="target_running"
    assert post("stop",targetId=first)["status"]=="ok"
    assert Path(post("list")["suggested"]).name=="Codex-Account7"
    assert first!=second
    if "--ui" in sys.argv:
        ui_test(url)


def main():
    release = gpkg.verify_package(str(ROOT / "dist"))
    with tempfile.TemporaryDirectory() as tmp, http.server.HTTPServer(("127.0.0.1",0),Host) as server:
        dest=Path(tmp)/"plugin"
        with zipfile.ZipFile(ROOT/"dist"/release["package"]["name"]) as z:
            z.extractall(dest)
        data=Path(tmp)/"用户 数据"
        for i in range(2,5):
            (data/f"Codex-Account{i}").mkdir(parents=True)
        event_name="Local\\ChatGPTLauncherTest_"+uuid.uuid4().hex
        event=kernel.CreateEventW(None,True,False,event_name)
        assert event
        threading.Thread(target=server.serve_forever,daemon=True).start()
        hello=dict(v=1,pluginId=release["id"],pluginDir=str(dest),token=TOKEN,
                   apiBase="http://127.0.0.1:"+str(server.server_port),stopEvent=event_name)
        proc=subprocess.Popen([str(dest/"chatgpt-launcher.exe")], stdin=subprocess.PIPE,stdout=subprocess.PIPE,
            env={**os.environ,"GHOST_PLUGIN_ID":release["id"],"APPDATA":str(data),"USERPROFILE":str(data)})
        try:
            proc.stdin.write(json.dumps(hello).encode()+b"\n")
            proc.stdin.flush()
            ack=json.loads(proc.stdout.readline())
            assert ack["ok"],ack
            exercise(ack["uiUrl"],data)
        finally:
            kernel.SetEvent(event)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                raise
            kernel.CloseHandle(event)
            server.shutdown()
        assert proc.returncode==0
        print("PASS: package, handshake, discovery, profile isolation, host requests, lifecycle, shutdown")


if __name__=="__main__":
    main()
