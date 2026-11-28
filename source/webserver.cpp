// GullDW - PS4 Multi-Thread Downloader
// webserver.cpp - embedded HTTP server: REST API + single-page web UI
//
// Open http://<PS4_IP>:8080 from any phone/PC browser on the same network:
//  - paste a direct .pkg URL, pick thread count, hit "Start Download"
//  - watch progress live, stop/resume, trigger install
#include "webserver.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <map>
#include <vector>

#include "downloader.hpp"
#include "http_client.hpp"
#include "json.hpp"
#include "log.hpp"
#include "util.hpp"

namespace web {

namespace {

const char* INDEX_HTML = R"__GULLHTML__(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>GullDW - PS4 Multi-Thread Downloader</title>
<style>
:root{
  --bg:#0f1219; --panel:#171c26; --panel2:#1d2432; --line:#2a3345;
  --text:#e8ecf3; --muted:#8b95a8; --accent:#e8734a; --accent2:#38bdf8;
  --ok:#3ecf8e; --warn:#f5c542; --err:#ef5350;
}
*{box-sizing:border-box; margin:0; padding:0;}
body{background:var(--bg); color:var(--text);
  font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Helvetica,Arial,sans-serif;
  min-height:100vh;}
.wrap{max-width:860px; margin:0 auto; padding:18px 14px 90px;}
header{display:flex; align-items:center; gap:12px; margin-bottom:18px;}
.logo{width:42px;height:42px;border-radius:10px;background:linear-gradient(160deg,#1b2230,#0f1219);
  display:flex;align-items:center;justify-content:center;flex-direction:column;gap:3px;border:1px solid var(--line);}
.logo .ar{width:0;height:0;border-left:7px solid transparent;border-right:7px solid transparent;border-top:9px solid #f0f4fa;}
.logo .bar{width:16px;height:3px;border-radius:2px;background:var(--accent);}
h1{font-size:20px; font-weight:700;}
h1 span{color:var(--accent);}
.sub{color:var(--muted); font-size:12px; margin-top:2px;}
.card{background:var(--panel); border:1px solid var(--line); border-radius:14px; padding:16px; margin-bottom:16px;}
.card h2{font-size:14px; text-transform:uppercase; letter-spacing:.08em; color:var(--muted); margin-bottom:12px;}
.row{display:flex; gap:10px; flex-wrap:wrap;}
input[type=text],select{background:var(--panel2); border:1px solid var(--line); color:var(--text);
  border-radius:10px; padding:11px 12px; font-size:14px; outline:none; width:100%;}
input[type=text]:focus{border-color:var(--accent);}
.url{flex:1 1 340px;}
.th{flex:0 0 110px;}
.name{flex:0 1 200px;}
button{background:var(--accent); border:none; color:#fff; font-weight:700; font-size:14px;
  border-radius:10px; padding:11px 18px; cursor:pointer;}
button.sec{background:var(--panel2); border:1px solid var(--line); color:var(--text); font-weight:600; padding:7px 12px; font-size:12.5px;}
button.go{background:var(--accent2); color:#06232f;}
button:disabled{opacity:.45; cursor:default;}
.job{background:var(--panel); border:1px solid var(--line); border-radius:14px; padding:14px; margin-bottom:12px;}
.jt{display:flex; justify-content:space-between; align-items:baseline; gap:8px;}
.jn{font-weight:700; font-size:14.5px; word-break:break-all;}
.badge{font-size:11px; font-weight:700; padding:3px 9px; border-radius:999px; white-space:nowrap; text-transform:uppercase; letter-spacing:.05em;}
.badge.running{background:#173a5e; color:var(--accent2);}
.badge.done{background:#123527; color:var(--ok);}
.badge.failed{background:#3a1717; color:var(--err);}
.badge.stopped{background:#3a3117; color:var(--warn);}
.badge.queued{background:#242a37; color:var(--muted);}
.badge.installing{background:#173a5e; color:var(--accent2);}
.badge.installed{background:#123527; color:var(--ok);}
.badge.install_failed{background:#3a1717; color:var(--err);}
.bar{background:#0c0f15; border-radius:8px; height:14px; margin:10px 0 6px; overflow:hidden; position:relative;}
.bar i{display:block; height:100%; background:linear-gradient(90deg,var(--accent2),var(--accent)); border-radius:8px; transition:width .5s;}
.jmeta{display:flex; gap:14px; color:var(--muted); font-size:12.5px; flex-wrap:wrap;}
.jmeta b{color:var(--text); font-weight:600;}
.thbars{display:flex; gap:5px; margin-top:8px; flex-wrap:wrap;}
.thbars i{display:block; width:34px; height:6px; border-radius:4px; background:var(--accent2); opacity:.9;}
.thbars i.idle{background:#2a3345; opacity:.5;}
.jerr{color:var(--err); font-size:12.5px; margin-top:6px; word-break:break-word;}
.jactions{display:flex; gap:8px; margin-top:10px; flex-wrap:wrap;}
.jurl{color:var(--muted); font-size:11.5px; word-break:break-all; margin-top:4px;}
footer{position:fixed; bottom:0; left:0; right:0; background:rgba(15,18,25,.92); border-top:1px solid var(--line);
  padding:9px 14px; font-size:12px; color:var(--muted); backdrop-filter:blur(6px);}
footer b{color:var(--text);}
#toast{position:fixed; top:14px; left:50%; transform:translateX(-50%); background:var(--panel2);
  border:1px solid var(--line); color:var(--text); padding:10px 16px; border-radius:10px; font-size:13px;
  display:none; z-index:10; max-width:90vw;}
.empty{color:var(--muted); text-align:center; padding:28px 0; font-size:13.5px;}
</style>
</head>
<body>
<div id="toast"></div>
<div class="wrap">
  <header>
    <div class="logo"><span class="ar"></span><span class="bar"></span></div>
    <div>
      <h1>Gull<span>DW</span></h1>
      <div class="sub">PS4 Multi-Thread Downloader &middot; web remote</div>
    </div>
  </header>

  <div class="card">
    <h2>Add download</h2>
    <form id="addForm">
      <div class="row">
        <input class="url" id="url" type="text" placeholder="https://host/game-update.pkg" autocomplete="off" spellcheck="false">
      </div>
      <div class="row" style="margin-top:10px;">
        <input class="name" id="name" type="text" placeholder="File name (optional)" autocomplete="off" spellcheck="false">
        <select class="th" id="threads">
          <option value="1">1 thread</option>
          <option value="2">2 threads</option>
          <option value="4">4 threads</option>
          <option value="8" selected>8 threads</option>
          <option value="16">16 threads</option>
        </select>
        <button type="submit">Start Download</button>
      </div>
    </form>
  </div>

  <div class="card">
    <h2>Downloads</h2>
    <div id="jobs"><div class="empty">Loading&hellip;</div></div>
  </div>
</div>
<footer>Keep this page open &middot; app must stay running on the PS4 &middot; <b id="hdr-info">GullDW 1.00</b></footer>

<script>
function fmtSize(b){
  if(!b && b!==0) return '-';
  if(b < 1024) return b+' B';
  if(b < 1048576) return (b/1024).toFixed(1)+' KB';
  if(b < 1073741824) return (b/1048576).toFixed(2)+' MB';
  return (b/1073741824).toFixed(2)+' GB';
}
function fmtSpd(s){ return s>0 ? (s/1048576).toFixed(1)+' MB/s' : '-'; }
function fmtEta(s){
  if(!s || s<=0) return '-';
  if(s>86400*30) return '-';
  var h=Math.floor(s/3600), m=Math.floor((s%3600)/60), x=Math.floor(s%60);
  if(h>0) return h+'h '+String(m).padStart(2,'0')+'m';
  if(m>0) return m+'m '+String(x).padStart(2,'0')+'s';
  return x+'s';
}
function esc(s){ var d=document.createElement('div'); d.textContent=s||''; return d.innerHTML; }
function toast(m){
  var t=document.getElementById('toast');
  t.textContent=m; t.style.display='block';
  clearTimeout(t._h); t._h=setTimeout(function(){t.style.display='none';}, 3500);
}
async function api(path, opts){
  var r = await fetch(path, opts||{});
  return await r.json();
}
function render(jobs, info){
  document.getElementById('hdr-info').textContent = info || 'GullDW 1.00';
  var el = document.getElementById('jobs');
  if(!jobs.length){ el.innerHTML='<div class="empty">No downloads yet - paste a .pkg URL above.</div>'; return; }
  var h='';
  jobs.forEach(function(j){
    var pct = j.total>0 ? Math.min(100, j.downloaded*100/j.total) : 0;
    var th='';
    if(j.workers && j.workers.length){
      j.workers.forEach(function(w){
        var f = w.segTotal>0 ? Math.min(100, w.segDone*100/w.segTotal) : 0;
        th += '<i style="width:34px" class="'+(w.active?'':'idle')+'" title="'+f.toFixed(0)+'%"></i>';
        th = th.replace('<i style="width:34px"', '<i style="width:34px;background:linear-gradient(90deg,var(--accent2) '+f.toFixed(0)+'%,#2a3345 '+f.toFixed(0)+'%)"');
      });
    }
    var meta='';
    if(j.state==='installing'){ meta='<div class="bar"><i style="width:'+pct+'%"></i></div><div class="jmeta"><span>Install progress: <b>'+pct.toFixed(0)+'%</b></span></div>'; }
    else {
      meta='<div class="bar"><i style="width:'+pct.toFixed(2)+'%"></i></div>'+
        '<div class="jmeta"><span><b>'+fmtSize(j.downloaded)+'</b> / '+fmtSize(j.total)+'</span>'+
        '<span>'+pct.toFixed(1)+'%</span>'+
        (j.state==='running'?'<span><b>'+fmtSpd(j.speedBps)+'</b></span><span>ETA '+fmtEta(j.etaSec)+'</span>':'')+
        '<span>'+j.threads+' conn</span></div>';
    }
    var acts='';
    if(j.state==='running'||j.state==='queued') acts='<button class="sec" onclick="doAct('+j.id+',\'stop\')">Stop</button>';
    else if(j.state==='stopped'||j.state==='failed') acts='<button class="sec" onclick="doAct('+j.id+',\'resume\')">Resume</button>';
    if(j.state==='done'||j.state==='install_failed') acts+='<button class="go" onclick="doAct('+j.id+',\'install\')">Install on PS4</button>';
    if(j.state!=='running'&&j.state!=='queued') acts+='<button class="sec" onclick="doAct('+j.id+',\'remove\')">Remove</button>';
    h+='<div class="job">'+
      '<div class="jt"><div class="jn">'+esc(j.name)+'</div><span class="badge '+j.state+'">'+j.state.replace('_',' ')+'</span></div>'+
      '<div class="jurl">'+esc(j.url)+'</div>'+ meta + (th?'<div class="thbars">'+th+'</div>':'') +
      (j.error?'<div class="jerr">'+esc(j.error)+'</div>':'')+
      (acts?'<div class="jactions">'+acts+'</div>':'')+
      '</div>';
  });
  el.innerHTML=h;
}
let pollTimer=null;
async function refresh(){
  try{
    var d = await api('/api/status');
    render(d.jobs||[], d.info);
  }catch(e){ /* console down or app busy */ }
}
pollTimer=setInterval(refresh, 1000);
refresh();

document.getElementById('addForm').addEventListener('submit', async function(ev){
  ev.preventDefault();
  var url=document.getElementById('url').value.trim();
  var name=document.getElementById('name').value.trim();
  var threads=parseInt(document.getElementById('threads').value,10);
  if(!url){ toast('Please paste a .pkg URL'); return; }
  try{
    var r = await api('/api/add', {method:'POST', headers:{'Content-Type':'application/json'},
      body: JSON.stringify({url:url, name:name, threads:threads})});
    if(r.ok){ toast('Download started: '+(r.name||url)); document.getElementById('url').value=''; document.getElementById('name').value=''; }
    else toast('Failed: '+(r.error||'unknown'));
  }catch(e){ toast('Request failed: '+e); }
});
async function doAct(id, action){
  try{
    var r = await api('/api/'+action+'?id='+id);
    if(action==='install' && r.ok) toast('Install task registered - see the PS4 notification center');
    else if(!r.ok) toast('Failed: '+(r.error||'unknown'));
  }catch(e){ toast('Request failed: '+e); }
  refresh();
}
</script>
</body>
</html>)__GULLHTML__";

int send_all(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

void respond(int fd, int status, const char* contentType, const std::string& body) {
    const char* statusText = status == 200 ? "OK" : (status == 400 ? "Bad Request" : "Not Found");
    std::string h = util::sprintf_str(
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Cache-Control: no-store\r\n"
        "\r\n",
        status, statusText, contentType, body.size());
    send_all(fd, h.data(), h.size());
    if (!body.empty()) send_all(fd, body.data(), body.size());
}

void respond_json(int fd, const std::string& body) {
    respond(fd, 200, "application/json; charset=utf-8", body);
}

} // namespace

bool WebServer::start(dl::Downloader* dlw, int port, std::string& errText) {
    dl_ = dlw;
    port_ = port;

    listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) {
        errText = "socket() failed: " + std::string(strerror(errno));
        return false;
    }
    int reuse = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port_);

    if (bind(listenFd_, (sockaddr*)&addr, sizeof(addr)) != 0) {
        errText = "bind(0.0.0.0:" + std::to_string(port_) + ") failed: " + strerror(errno);
        close(listenFd_);
        listenFd_ = -1;
        return false;
    }
    if (listen(listenFd_, 8) != 0) {
        errText = "listen() failed";
        close(listenFd_);
        listenFd_ = -1;
        return false;
    }

    running_.store(true);
    th_ = std::thread([this]() { accept_loop(); });
    LOGI("web server listening on port %d", port_);
    return true;
}

void WebServer::stop() {
    if (!running_.load()) return;
    running_.store(false);
    if (listenFd_ >= 0) {
        shutdown(listenFd_, SHUT_RDWR);
        close(listenFd_);
        listenFd_ = -1;
    }
    if (th_.joinable()) th_.join();
    LOGI("web server stopped");
}

void WebServer::accept_loop() {
    while (running_.load()) {
        sockaddr_in client;
        socklen_t clen = sizeof(client);
        int fd = accept(listenFd_, (sockaddr*)&client, &clen);
        if (fd < 0) {
            if (!running_.load()) break;
            continue;
        }
        // handle in a detached thread (few connections, short-lived)
        uint32_t clientIp = client.sin_addr.s_addr;
        std::thread([this, fd, clientIp]() { handle_connection(fd, clientIp); }).detach();
    }
}

void WebServer::handle_connection(int fd, uint32_t clientAddr) {
    (void)clientAddr;
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string raw;
    char buf[4096];
    // read request head
    while (raw.find("\r\n\r\n") == std::string::npos && raw.size() < 16384) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            close(fd);
            return;
        }
        raw.append(buf, (size_t)n);
    }

    // request line: METHOD PATH HTTP/1.x
    size_t lineEnd = raw.find("\r\n");
    std::string line = raw.substr(0, lineEnd);
    size_t sp1 = line.find(' ');
    size_t sp2 = line.rfind(' ');
    if (sp1 == std::string::npos || sp2 <= sp1) {
        respond(fd, 404, "text/plain", "bad request");
        close(fd);
        return;
    }
    std::string method = line.substr(0, sp1);
    std::string path = line.substr(sp1 + 1, sp2 - sp1 - 1);

    // find body (Content-Length)
    size_t bodyStart = raw.find("\r\n\r\n") + 4;
    size_t contentLen = 0;
    {
        std::string lower = util::to_lower(raw.substr(0, bodyStart));
        size_t pos = lower.find("content-length:");
        if (pos != std::string::npos) {
            contentLen = (size_t)strtoull(raw.c_str() + pos + 15, nullptr, 10);
        }
    }
    while (raw.size() < bodyStart + contentLen && contentLen < (1 << 20)) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, (size_t)n);
    }
    std::string body = raw.substr(bodyStart);

    // query string
    std::string pathOnly = path;
    std::map<std::string, std::string> query;
    size_t qm = path.find('?');
    if (qm != std::string::npos) {
        pathOnly = path.substr(0, qm);
        for (const auto& kv : util::split(path.substr(qm + 1), '&')) {
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            query[util::url_decode(kv.substr(0, eq))] = util::url_decode(kv.substr(eq + 1));
        }
    }

    if (method == "GET" && (pathOnly == "/" || pathOnly == "/index.html")) {
        respond(fd, 200, "text/html; charset=utf-8", INDEX_HTML);
    } else if (method == "GET" && pathOnly == "/api/status") {
        std::string out;
        route_get_status(out);
        respond_json(fd, out);
    } else if ((method == "POST" && pathOnly == "/api/add") ||
               (method == "GET" && pathOnly == "/api/add")) {
        std::string out;
        route_add(body.empty() ? (query.count("url") ? "url=" + query["url"] +
                                                             (query.count("threads") ? "&threads=" + query["threads"] : "") +
                                                             (query.count("name") ? "&name=" + query["name"] : "")
                                                       : "")
                               : body,
                  out);
        respond_json(fd, out);
    } else if (method == "GET" && pathOnly == "/api/stop") {
        std::string err;
        bool ok = dl_ ? dl_->stop((uint64_t)strtoull(query["id"].c_str(), nullptr, 10), err) : false;
        respond_json(fd, ok ? "{\"ok\":true}" :
                              "{\"ok\":false,\"error\":\"" + util::json_escape(err) + "\"}");
    } else if (method == "GET" && pathOnly == "/api/resume") {
        std::string err;
        bool ok = dl_ ? dl_->resume((uint64_t)strtoull(query["id"].c_str(), nullptr, 10), err) : false;
        respond_json(fd, ok ? "{\"ok\":true}" :
                              "{\"ok\":false,\"error\":\"" + util::json_escape(err) + "\"}");
    } else if (method == "GET" && pathOnly == "/api/install") {
        std::string err;
        bool ok = dl_ ? dl_->install((uint64_t)strtoull(query["id"].c_str(), nullptr, 10), err) : false;
        respond_json(fd, ok ? "{\"ok\":true}" :
                              "{\"ok\":false,\"error\":\"" + util::json_escape(err) + "\"}");
    } else if (method == "GET" && pathOnly == "/api/remove") {
        std::string err;
        bool ok = dl_ ? dl_->remove((uint64_t)strtoull(query["id"].c_str(), nullptr, 10), err) : false;
        respond_json(fd, ok ? "{\"ok\":true}" :
                              "{\"ok\":false,\"error\":\"" + util::json_escape(err) + "\"}");
    } else if (method == "GET" && pathOnly == "/api/version") {
        respond_json(fd, "{\"app\":\"GullDW\",\"version\":\"1.00\",\"https\":\"" +
                             std::string(httpx::https_supported() ? "yes" : "no") + "\"}");
    } else {
        respond(fd, 404, "text/plain", "not found");
    }
    close(fd);
}

void WebServer::route_get_status(std::string& body) {
    mini::Json root;
    root.type = mini::Json::Type::Obj;
    root.obj["app"] = mini::Json::str_val("GullDW");
    root.obj["version"] = mini::Json::str_val("1.00");
    root.obj["info"] = mini::Json::str_val(std::string("GullDW 1.00 - ") + dl::PKG_DIR);

    mini::Json arr;
    arr.type = mini::Json::Type::Arr;
    for (const auto& v : dl_->list()) {
        mini::Json j;
        j.type = mini::Json::Type::Obj;
        j.obj["id"] = mini::Json::num_val((double)v.id);
        j.obj["url"] = mini::Json::str_val(v.url);
        j.obj["name"] = mini::Json::str_val(v.name);
        j.obj["total"] = mini::Json::num_val((double)v.total);
        j.obj["downloaded"] = mini::Json::num_val((double)v.downloaded);
        j.obj["speed"] = mini::Json::num_val(v.speedBps);
        j.obj["eta"] = mini::Json::num_val((double)v.etaSec);
        j.obj["threads"] = mini::Json::num_val((double)v.threads);
        j.obj["state"] = mini::Json::str_val(dl::state_name(v.state));
        if (!v.error.empty()) j.obj["error"] = mini::Json::str_val(v.error);
        mini::Json ws;
        ws.type = mini::Json::Type::Arr;
        for (const auto& w : v.workers) {
            mini::Json wj;
            wj.type = mini::Json::Type::Obj;
            wj.obj["segTotal"] = mini::Json::num_val((double)w.segTotal);
            wj.obj["segDone"] = mini::Json::num_val((double)w.segDone);
            wj.obj["active"] = mini::Json::bool_val(w.active);
            ws.arr.push_back(wj);
        }
        j.obj["workers"] = ws;
        arr.arr.push_back(j);
    }
    root.obj["jobs"] = arr;
    body = root.dump();
}

void WebServer::route_add(const std::string& body, std::string& bodyOut) {
    std::string url, name;
    int threads = 8;

    std::string trimmed = util::trim(body);
    if (!trimmed.empty() && trimmed[0] == '{') {
        bool ok = false;
        mini::Json j = mini::Json::parse(trimmed, &ok);
        if (ok) {
            url = j.get_str("url");
            name = j.get_str("name");
            threads = (int)j.get_num("threads", 8);
        }
    } else {
        // x-www-form-urlencoded / query-string fallback
        for (const auto& kv : util::split(trimmed, '&')) {
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            std::string k = util::url_decode(kv.substr(0, eq));
            std::string v = util::url_decode(kv.substr(eq + 1));
            if (k == "url") url = v;
            else if (k == "name") name = v;
            else if (k == "threads") threads = atoi(v.c_str());
        }
    }

    if (threads < 1) threads = 1;
    if (threads > dl::MAX_WORKERS) threads = dl::MAX_WORKERS;

    std::string err;
    uint64_t id = dl_ ? dl_->add(url, threads, name, err) : 0;
    if (id != 0) {
        dl::JobView v;
        dl_->get(id, v);
        bodyOut = "{\"ok\":true,\"id\":" + std::to_string(id) + ",\"name\":\"" +
                  util::json_escape(v.name) + "\"}";
        LOGI("web: added job %llu (%s, %d threads)", (unsigned long long)id,
             util::trim(url).substr(0, 120).c_str(), threads);
    } else {
        bodyOut = "{\"ok\":false,\"error\":\"" + util::json_escape(err.empty() ? "invalid request" : err) +
                  "\"}";
    }
}

} // namespace web
