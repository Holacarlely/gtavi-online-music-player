#pragma once

namespace radio {

inline constexpr const char* kWebUiHtml = R"HTML(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>GTA VI 车载电台控制台</title>
<style>
:root{
  --bg:#0f0e11; --panel:#19171c; --panel2:#221f27; --border:#2e2a35;
  --red:#ec4141; --red2:#ff5c5c; --text:#f3f2f6; --muted:#9a95a6; --ok:#35c47c;
}
*{box-sizing:border-box;margin:0;padding:0}
body{background:radial-gradient(circle at top right,#291217 0%,var(--bg) 45%);color:var(--text);
  font-family:"Microsoft YaHei","PingFang SC",system-ui,-apple-system,sans-serif;min-height:100vh;padding-bottom:96px}
header{display:flex;align-items:center;justify-content:space-between;gap:14px;padding:16px 24px;
  background:rgba(25,23,28,.9);backdrop-filter:blur(12px);border-bottom:1px solid var(--border);position:sticky;top:0;z-index:20}
.brand{display:flex;align-items:center;gap:12px}
.logo{width:36px;height:36px;border-radius:10px;background:linear-gradient(135deg,var(--red),#b81d24);
  display:flex;align-items:center;justify-content:center;font-weight:900;font-size:18px;box-shadow:0 4px 16px rgba(236,65,65,.4)}
.brand h1{font-size:18px;font-weight:700}
.brand small{display:block;color:var(--muted);font-size:12px}
.ver-chip{display:inline-block;margin-left:8px;padding:1px 7px;border-radius:999px;
  background:rgba(236,65,65,.16);border:1px solid rgba(236,65,65,.45);color:#ff8f8f;
  font-size:11px;font-weight:600;letter-spacing:.2px;vertical-align:middle}
.fork-tag{color:var(--red2);font-weight:600}
.pill{display:inline-flex;align-items:center;gap:8px;padding:6px 12px;border-radius:999px;
  background:var(--panel2);border:1px solid var(--border);font-size:13px}
.dot{width:8px;height:8px;border-radius:50%;background:var(--muted)}
.dot.on{background:var(--ok);box-shadow:0 0 8px var(--ok)}
.dot.red{background:var(--red)}
.account-bar{display:flex;align-items:center;gap:10px}
.avatar{width:30px;height:30px;border-radius:50%;object-fit:cover;border:1px solid var(--border);display:none}
button{background:var(--panel2);color:var(--text);border:1px solid var(--border);border-radius:8px;
  padding:8px 14px;font-size:13px;cursor:pointer;transition:.15s;font-family:inherit}
button:hover{border-color:var(--red);background:#2b2530}
button.primary{background:var(--red);border-color:var(--red);color:#fff;font-weight:600}
button.primary:hover{background:var(--red2)}
button.small{padding:5px 10px;font-size:12px}
main{max-width:1280px;margin:20px auto;padding:0 20px;display:grid;grid-template-columns:300px 1fr;gap:18px}
@media(max-width:900px){main{grid-template-columns:1fr}}
.card{background:var(--panel);border:1px solid var(--border);border-radius:14px;padding:16px}
.card h2{font-size:15px;margin-bottom:12px;display:flex;align-items:center;justify-content:space-between}
.qr-box{display:flex;flex-direction:column;align-items:center;gap:10px;padding:14px;
  background:var(--panel2);border-radius:12px;text-align:center}
.qr-img{width:190px;height:190px;background:#fff;border-radius:10px;padding:6px;display:block}
.qr-status{font-size:13px;color:var(--muted)}
.qr-status.ok{color:var(--ok);font-weight:600}
.qr-status.warn{color:#ffb84d}
.cookie-area{width:100%;margin-top:8px;display:none}
textarea,input[type=text],select{width:100%;background:#121015;color:var(--text);border:1px solid var(--border);
  border-radius:8px;padding:8px 10px;font-size:13px;font-family:inherit}
.pl-list{display:flex;flex-direction:column;gap:6px;max-height:420px;overflow-y:auto;margin-top:8px}
.pl-item{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:9px 11px;
  border-radius:9px;background:var(--panel2);cursor:pointer;border:1px solid transparent;font-size:13px}
.pl-item:hover{border-color:#443c4f}
.pl-item.active{border-color:var(--red);background:rgba(236,65,65,.14)}
.pl-item .cnt{font-size:11px;color:var(--muted);flex-shrink:0}
.tabs{display:flex;gap:8px;margin-bottom:12px;flex-wrap:wrap}
.tab{padding:7px 14px;border-radius:8px;background:var(--panel2);cursor:pointer;font-size:13px;border:1px solid var(--border)}
.tab.active{background:var(--red);border-color:var(--red);color:#fff;font-weight:600}
.search-row{display:flex;gap:8px;margin-bottom:12px}
.tracks{display:flex;flex-direction:column;gap:4px;max-height:520px;overflow-y:auto}
.track{display:grid;grid-template-columns:34px 1fr 180px 58px;align-items:center;gap:10px;
  padding:9px 12px;border-radius:9px;cursor:pointer;font-size:13px}
.track:hover{background:var(--panel2)}
.track.active{background:rgba(236,65,65,.18);color:#fff}
.track .idx{color:var(--muted);text-align:center;font-size:12px}
.track.active .idx{color:var(--red);font-weight:700}
.track .t-name{white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-weight:500}
.track .t-art{color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-size:12px}
.track .t-dur{color:var(--muted);text-align:right;font-size:12px}
.cfg-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:12px}
.cfg-item label{display:block;font-size:12px;color:var(--muted);margin-bottom:5px}
.player-bar{position:fixed;left:0;right:0;bottom:0;height:82px;background:rgba(20,18,24,.96);
  backdrop-filter:blur(16px);border-top:1px solid var(--border);display:grid;
  grid-template-columns:1.2fr 1.6fr 1fr;align-items:center;gap:16px;padding:0 24px;z-index:30}
.now-left{display:flex;align-items:center;gap:12px;min-width:0}
.now-cover{width:54px;height:54px;border-radius:8px;object-fit:cover;background:#261a1d;border:1px solid var(--border);flex-shrink:0}
.now-meta{min-width:0}
.now-title{font-size:14px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.now-artist{font-size:12px;color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:2px}
.now-mid{display:flex;flex-direction:column;align-items:center;gap:6px}
.ctrl-btns{display:flex;align-items:center;gap:12px}
.play-btn{width:38px;height:38px;border-radius:50%;padding:0;display:flex;align-items:center;justify-content:center;
  background:var(--red);border:none;color:#fff;font-size:15px}
.play-btn:hover{background:var(--red2)}
.prog-wrap{display:flex;align-items:center;gap:8px;width:100%;max-width:440px;font-size:11px;color:var(--muted)}
.prog-bg{flex:1;height:4px;border-radius:2px;background:#332f3c;overflow:hidden}
.prog-fill{height:100%;width:0%;background:var(--red);transition:width .25s linear}
.now-right{display:flex;align-items:center;justify-content:flex-end;gap:10px}
input[type=range]{accent-color:var(--red);width:100px}
.hint-toast{position:fixed;top:74px;right:24px;background:var(--red);color:#fff;padding:10px 16px;
  border-radius:10px;font-size:13px;box-shadow:0 8px 24px rgba(0,0,0,.45);display:none;z-index:40}
.providers{display:flex;gap:4px;background:var(--panel2);border:1px solid var(--border);border-radius:10px;padding:3px}
.prov{border:0;background:transparent;color:var(--muted);font-size:12px;padding:5px 12px;border-radius:8px;cursor:pointer;font-family:inherit}
.prov.active{background:var(--red);color:#fff}
</style>
</head>
<body>
<header>
  <div class="brand">
    <div class="logo" id="brandLogo">云</div>
    <div>
      <h1><span id="brandTitle">GTA VI 车载电台</span><span class="ver-chip" id="verTag">v0.3.5-CYBERLEEK</span></h1>
      <small><span class="fork-tag" id="forkTag">CYBERLEEK 增强版</span> · 维护 <span id="maintTag">Carlely</span> · 基于上游原版 v0.1.0 修改 · 独立运行（脱离 Kerosene）· 网页扫码登录并持久化保存 Cookie · 交流群 914538555「雷奥奈达州旅游指南」</small>
    </div>
  </div>
  <div class="providers">
    <button class="prov active" data-provider="0" onclick="setProvider(0)">网易云</button>
    <button class="prov" data-provider="1" onclick="setProvider(1)">QQ音乐</button>
  </div>
  <div class="pill"><span class="dot" id="carDot"></span><span id="gameRadio">未连接游戏 / 独立模式</span></div>
  <div class="account-bar">
    <img id="accAvatar" class="avatar" alt="">
    <span id="accName" style="font-size:13px;color:var(--muted)">未登录</span>
    <button id="btnLogout" class="small" style="display:none" onclick="doLogout()">退出登录</button>
  </div>
</header>

<div id="toast" class="hint-toast"></div>

<main>
  <div style="display:flex;flex-direction:column;gap:16px">
    <section class="card" id="loginCard">
      <h2>
        <span id="loginTitle">网易云音乐扫码登录</span>
        <button class="small" onclick="startQr()">刷新二维码</button>
      </h2>
      <div class="qr-box">
        <img id="qrImg" class="qr-img" alt="等待生成二维码">
        <div id="qrStatus" class="qr-status">正在获取二维码...</div>
        <div id="loginTip" style="font-size:11px;color:var(--muted)">请使用手机 <b>网易云音乐 App</b> 扫一扫登录，Cookie 会自动保存</div>
        <button class="small" onclick="toggleCookieBox()">手动粘贴 Cookie 备用</button>
        <div class="cookie-area" id="cookieBox">
          <textarea id="cookieInput" rows="3" placeholder="粘贴 MUSIC_U=...; __csrf=..."></textarea>
          <button class="primary small" style="margin-top:6px;width:100%" onclick="saveManualCookie()">验证并保存 Cookie</button>
        </div>
      </div>
    </section>

    <section class="card">
      <h2><span>歌单 / 频道</span><span id="plCount" style="font-size:12px;color:var(--muted)"></span></h2>
      <div class="pl-list" id="plList"></div>
    </section>
  </div>

  <div style="display:flex;flex-direction:column;gap:16px">
    <section class="card">
      <div class="tabs">
        <div class="tab active" id="tabQueue" onclick="switchTab('queue')">当前播放队列</div>
        <div class="tab" id="tabSearch" onclick="switchTab('search')">在线搜歌</div>
        <div class="tab" id="tabSettings" onclick="switchTab('settings')">车载联动与卡片设置</div>
      </div>

      <div id="paneQueue">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:10px">
          <span id="queueHeader" style="font-size:13px;color:var(--muted)">正在加载...</span>
          <span id="statusHint" style="font-size:12px;color:var(--red2)"></span>
        </div>
        <div class="tracks" id="trackList"></div>
        <div id="queuePager" style="display:flex;align-items:center;justify-content:center;gap:14px;margin-top:12px">
          <button class="small" id="btnPrevPage" onclick="gotoPage(qPage-1)">← 上一页</button>
          <span id="pageInfo" style="font-size:12px;color:var(--muted)">第 1 / 1 页</span>
          <button class="small" id="btnNextPage" onclick="gotoPage(qPage+1)">下一页 →</button>
        </div>
      </div>

      <div id="paneSearch" style="display:none">
        <div class="search-row">
          <input type="text" id="searchInput" placeholder="输入歌名、歌手或专辑名，按回车搜索..." onkeydown="if(event.key==='Enter')doSearch()">
          <button class="primary" onclick="doSearch()">搜索</button>
        </div>
        <div class="tracks" id="searchList"></div>
      </div>

      <div id="paneSettings" style="display:none">
        <div class="cfg-grid">
          <div class="cfg-item">
            <label>启用车载电台联动</label>
            <select id="cfgEnabled" onchange="saveCfg()">
              <option value="1">开启</option><option value="0">关闭</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>车内自动播放触发方式</label>
            <select id="cfgTrigger" onchange="saveCfg()">
              <option value="0">关闭游戏电台时播放</option>
              <option value="1">切到 ON DEMAND 频道时播放</option>
              <option value="2">进入任意载具即播放</option>
              <option value="3">仅手动控制</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>下车 / 切回游戏电台自动暂停</label>
            <select id="cfgPauseExit" onchange="saveCfg()">
              <option value="1">开启</option><option value="0">关闭</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>播放模式</label>
            <select id="cfgPlayMode" onchange="saveCfg()">
              <option value="0">列表循环</option>
              <option value="1">随机播放</option>
              <option value="2">单曲循环</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>音频音质</label>
            <select id="cfgQuality" onchange="saveCfg()">
              <option value="0">标准音质 (128k MP3)</option>
              <option value="1">极高音质 (320k MP3)</option>
              <option value="2">无损音质 (FLAC，需黑胶 VIP)</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>手柄车内快捷键</label>
            <select id="cfgPad" onchange="saveCfg()">
              <option value="1">按住右摇杆 + 十字键</option>
              <option value="2">A 播放暂停 / X 下一首</option>
              <option value="0">关闭</option>
            </select>
          </div>
          <div class="cfg-item" style="grid-column:1/-1">
            <label>手柄呼出菜单（左边修饰键 + 右边触发键；修饰键选「不需要」就是单键呼出）</label>
            <div style="display:flex;gap:8px;align-items:center">
              <select id="cfgPadMod" onchange="syncPadTrigHint();saveCfg()" style="flex:1">
                <option value="0">不需要（单键）</option>
                <option value="10">RB</option>
                <option value="9">LB</option>
                <option value="12">RS（右摇杆按下）</option>
                <option value="11">LS（左摇杆按下）</option>
                <option value="15">START（菜单键）</option>
                <option value="16">BACK（视图键）</option>
                <option value="1">十字键 上</option>
                <option value="2">十字键 下</option>
                <option value="3">十字键 左</option>
                <option value="4">十字键 右</option>
                <option value="5">A</option>
                <option value="6">B</option>
                <option value="7">X</option>
                <option value="8">Y</option>
                <option value="14">RT（扳机 · 不推荐）</option>
                <option value="13">LT（扳机 · 不推荐）</option>
              </select>
              <span style="color:var(--muted);font-size:14px">+</span>
              <select id="cfgPadKey" onchange="syncPadTrigHint();saveCfg()" style="flex:1">
                <option value="0">关闭（不用手柄呼出）</option>
                <option value="9">LB</option>
                <option value="10">RB</option>
                <option value="12">RS（右摇杆按下）</option>
                <option value="11">LS（左摇杆按下）</option>
                <option value="15">START（菜单键）</option>
                <option value="16">BACK（视图键）</option>
                <option value="7">X</option>
                <option value="8">Y</option>
                <option value="3">十字键 左（需配肩键）</option>
                <option value="4">十字键 右（需配肩键）</option>
                <option value="1">十字键 上（需配肩键）</option>
                <option value="2">十字键 下（需配肩键）</option>
                <option value="5">A（需配肩键）</option>
                <option value="6">B（需配肩键）</option>
                <option value="14">RT（扳机 · 不推荐）</option>
                <option value="13">LT（扳机 · 不推荐）</option>
              </select>
            </div>
          </div>
          <div class="cfg-item" id="padTrigHint" style="display:none;grid-column:1/-1">
            <div style="font-size:12px;color:#d8a24a;line-height:1.6">
              扳机在游戏里是油门 / 刹车，用来开菜单会顺带踩下去。建议改用 LB / RB 这类肩键。
            </div>
          </div>
          <div class="cfg-item">
            <label>游戏内歌曲悬浮卡片</label>
            <select id="cfgCardMode" onchange="saveCfg()">
              <option value="1">切歌 / 上车时显示</option>
              <option value="2">载具内保持显示</option>
              <option value="3">非载具（步行/跑步）时显示</option>
              <option value="4">始终显示</option>
              <option value="0">关闭</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>卡片停靠位置</label>
            <select id="cfgCardPos" onchange="saveCfg()">
              <option value="0">右上角</option><option value="1">左上角</option><option value="2">顶部居中</option>
              <option value="3">右下角</option><option value="4">左下角</option><option value="5">底部居中</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>卡片缩放比例 (<span id="cfgSizeVal">100%</span>)</label>
            <input type="range" id="cfgCardSize" min="50" max="200" step="10" value="100" oninput="document.getElementById('cfgSizeVal').textContent=this.value+'%'" onchange="saveCfg()">
          </div>
          <div class="cfg-item">
            <label>歌词显示形式</label>
            <select id="cfgLyricMode" onchange="syncLyricGroups();saveCfg()">
              <option value="1">卡片内三行</option>
              <option value="2">独立歌词面板</option>
              <option value="0">关闭</option>
            </select>
          </div>
          <div id="grpLyricTrans" style="display:contents">
            <div class="cfg-item">
              <label>歌词翻译</label>
              <select id="cfgLyricTrans" onchange="saveCfg()">
                <option value="1">显示（有翻译时）</option>
                <option value="0">不显示</option>
              </select>
            </div>
          </div>
          <div id="grpCardLyric" style="display:contents">
            <div class="cfg-item">
              <label>卡片歌词位置</label>
              <select id="cfgLyricCardPos" onchange="saveCfg()">
                <option value="0">播放器下方</option><option value="1">播放器上方</option>
              </select>
            </div>
            <div class="cfg-item">
              <label>卡片歌词对齐</label>
              <select id="cfgLyricAlignCard" onchange="saveCfg()">
                <option value="0">居中</option><option value="1">靠左</option><option value="2">靠右</option>
              </select>
            </div>
            <div class="cfg-item">
              <label>卡片歌词字号 (<span id="cfgLyricFontCardVal">100%</span>)</label>
              <input type="range" id="cfgLyricFontCard" min="50" max="200" step="10" value="100" oninput="document.getElementById('cfgLyricFontCardVal').textContent=this.value+'%'" onchange="saveCfg()">
            </div>
          </div>
          <div id="grpPanelLyric" style="display:contents">
            <div class="cfg-item">
              <label>歌词面板位置</label>
              <select id="cfgLyricPos" onchange="saveCfg()">
                <option value="-1">跟随悬浮窗（宽度同卡片）</option>
                <option value="5">底部居中</option><option value="4">左下角</option><option value="3">右下角</option>
                <option value="2">顶部居中</option><option value="1">左上角</option><option value="0">右上角</option>
              </select>
            </div>
            <div class="cfg-item">
              <label>歌词面板对齐</label>
              <select id="cfgLyricAlignPanel" onchange="saveCfg()">
                <option value="0">居中</option><option value="1">靠左</option><option value="2">靠右</option>
              </select>
            </div>
            <div class="cfg-item">
              <label>歌词面板字号 (<span id="cfgLyricFontPanelVal">100%</span>)</label>
              <input type="range" id="cfgLyricFontPanel" min="50" max="200" step="10" value="100" oninput="document.getElementById('cfgLyricFontPanelVal').textContent=this.value+'%'" onchange="saveCfg()">
            </div>
            <div class="cfg-item">
              <label>歌词面板整体缩放 (<span id="cfgLyricSizeVal">100%</span>)</label>
              <input type="range" id="cfgLyricSize" min="50" max="200" step="10" value="100" oninput="document.getElementById('cfgLyricSizeVal').textContent=this.value+'%'" onchange="saveCfg()">
            </div>
          </div>
          <div class="cfg-item">
            <label>过场动画时隐藏悬浮窗</label>
            <select id="cfgHideCut" onchange="saveCfg()">
              <option value="1">隐藏</option><option value="0">保持显示</option>
            </select>
          </div>
          <div class="cfg-item">
            <label>游戏暂停时隐藏悬浮窗</label>
            <select id="cfgHidePause" onchange="saveCfg()">
              <option value="1">隐藏</option><option value="0">保持显示</option>
            </select>
          </div>
        </div>
        <div style="margin-top:16px;padding-top:14px;border-top:1px solid var(--border)">
          <div style="font-size:13px;font-weight:600;margin-bottom:10px">游戏内热键</div>
          <div style="display:grid;grid-template-columns:1fr 1fr;gap:12px">
            <div class="cfg-item">
              <label>呼出菜单</label>
              <div style="display:flex;gap:8px;align-items:center">
                <b id="hkMenuName" style="font-size:13px;min-width:84px">F5</b>
                <button class="small" onclick="captureHotkey('menu',this)">设置</button>
              </div>
            </div>
            <div class="cfg-item">
              <label>播放 / 暂停</label>
              <div style="display:flex;gap:8px;align-items:center">
                <b id="hkPlayName" style="font-size:13px;min-width:84px">Alt+P</b>
                <button class="small" onclick="captureHotkey('play',this)">设置</button>
              </div>
            </div>
            <div class="cfg-item">
              <label>下一首</label>
              <div style="display:flex;gap:8px;align-items:center">
                <b id="hkNextName" style="font-size:13px;min-width:84px">Alt+→</b>
                <button class="small" onclick="captureHotkey('next',this)">设置</button>
              </div>
            </div>
            <div class="cfg-item">
              <label>上一首</label>
              <div style="display:flex;gap:8px;align-items:center">
                <b id="hkPrevName" style="font-size:13px;min-width:84px">Alt+←</b>
                <button class="small" onclick="captureHotkey('prev',this)">设置</button>
              </div>
            </div>
          </div>
          <div style="display:flex;justify-content:space-between;align-items:center;gap:12px;margin-top:10px;flex-wrap:wrap">
            <div style="font-size:12px;color:var(--muted)">点「设置」后按下新键即绑定（可带 Ctrl / Alt / Shift），Esc 取消。回车 / 退格 / Esc 保留给菜单，不能绑定。也可在游戏内 F5 → 车载联动 页设置。</div>
            <button class="small" onclick="resetHotkeys()">恢复默认</button>
          </div>
        </div>
        <div style="margin-top:16px;padding-top:14px;border-top:1px solid var(--border)">
          <div style="display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap">
            <div style="font-size:12px;color:var(--muted);line-height:1.7">
              缓存占用：<b id="cacheTotal" style="color:var(--text)">—</b>
              （封面 <span id="cacheArt">—</span> / 上限 100MB · 音频 <span id="cacheAudio">—</span> / 上限 400MB）<br>
              超出上限时自动从最久未使用的开始清理，只删超出部分。
            </div>
            <button class="small" id="btnClearCache" onclick="clearCacheNow()">清空所有缓存</button>
          </div>
        </div>
        <p style="margin-top:14px;font-size:12px;color:var(--muted)">
          所有设置自动保存至 <code>Larp\mods\NetEaseRadio\config.ini</code>，游戏内按 <b>F5</b> 可随时呼出独立中文菜单。
        </p>
      </div>
    </section>
  </div>
</main>

<footer class="player-bar">
  <div class="now-left">
    <img id="nowCover" class="now-cover" src="" alt="" onerror="this.style.opacity=0.2">
    <div class="now-meta">
      <div class="now-title" id="nowTitle">暂未播放</div>
      <div class="now-artist" id="nowArtist">请选择歌单或搜索歌曲</div>
    </div>
  </div>
  <div class="now-mid">
    <div class="ctrl-btns">
      <button class="small" onclick="apiPost('/api/prev')">⏮ 上一首</button>
      <button class="play-btn" id="btnPlay" onclick="apiPost('/api/toggle')">▶</button>
      <button class="small" onclick="apiPost('/api/next')">下一首 ⏭</button>
    </div>
    <div class="prog-wrap">
      <span id="posTxt">0:00</span>
      <div class="prog-bg"><div class="prog-fill" id="progFill"></div></div>
      <span id="durTxt">0:00</span>
    </div>
  </div>
  <div class="now-right">
    <span style="font-size:12px;color:var(--muted)">音量</span>
    <input type="range" id="volRange" min="0" max="100" value="70" oninput="onVolInput(this.value)">
    <span id="volTxt" style="font-size:12px;width:36px">70%</span>
  </div>
</footer>

<script>
let qrKey = '', qrTimer = null, qrImgTimer = null, qrImageMode = false;
let curProvider = 0, providerName = '网易云音乐';
let lastTrackId = '', lastLoggedIn = null, cfgLoaded = false, volDebounce = null;

function applyProviderUi(){
  document.querySelectorAll('.prov').forEach(el=>el.classList.toggle('active', Number(el.dataset.provider)===curProvider));
  providerName = curProvider===1 ? 'QQ音乐' : '网易云音乐';
  const logo = document.getElementById('brandLogo'); if(logo) logo.textContent = curProvider===1 ? 'Q' : '云';
  const bt = document.getElementById('brandTitle'); if(bt) bt.textContent = 'GTA VI ' + (curProvider===1?'QQ音乐':'网易云') + '车载电台';
  const lt = document.getElementById('loginTitle'); if(lt) lt.textContent = providerName + '扫码登录';
  const tip = document.getElementById('loginTip');
  if(tip) tip.innerHTML = '请使用手机 <b>' + providerName + '</b> 扫一扫登录，Cookie 会自动保存';
  const ci = document.getElementById('cookieInput');
  if(ci) ci.placeholder = curProvider===1 ? '粘贴 uin=...; qm_keyst=...; qqmusic_key=...' : '粘贴 MUSIC_U=...; __csrf=...';
}
async function setProvider(p){
  if(p === curProvider) return;
  showToast('正在切换到 ' + (p===1?'QQ音乐':'网易云音乐') + '…');
  await fetch('/api/provider',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({provider:p})});
  setTimeout(()=>location.reload(), 700);
}
let lastQueueSig = '', lastPlSig = '';
let qPage = 0, qPageSize = 100, qTotal = 0;

function queuePageCount(){ return Math.max(1, Math.ceil(qTotal / qPageSize)); }
function gotoPage(p){
  const pages = queuePageCount();
  if(p < 0) p = 0;
  if(p > pages - 1) p = pages - 1;
  if(p === qPage) return;
  qPage = p; lastQueueSig = '';
  loadQueue();
}

function showToast(msg){
  const el = document.getElementById('toast');
  el.textContent = msg; el.style.display = 'block';
  clearTimeout(el._t); el._t = setTimeout(()=>{ el.style.display = 'none'; }, 3000);
}
function fmtMs(ms){
  if(!ms || ms < 0) return '0:00';
  const s = Math.floor(ms/1000), m = Math.floor(s/60), r = s%60;
  return m + ':' + (r < 10 ? '0'+r : r);
}
async function apiGet(u){ const r = await fetch(u + (u.indexOf('?')>=0?'&':'?') + '_t=' + Date.now(), {cache:'no-store'}); return r.json(); }
async function apiPost(u, obj){
  const r = await fetch(u, {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(obj||{})});
  const j = await r.json();
  setTimeout(refreshState, 250);
  return j;
}
function toggleCookieBox(){
  const b = document.getElementById('cookieBox');
  b.style.display = b.style.display === 'block' ? 'none' : 'block';
}
async function saveManualCookie(){
  const ck = document.getElementById('cookieInput').value.trim();
  if(!ck){ showToast('请先粘贴 Cookie'); return; }
  const r = await apiPost('/api/cookie', {cookie: ck});
  if(r.ok){ showToast('Cookie 验证并保存成功！'); document.getElementById('cookieBox').style.display='none'; loadPlaylists(); }
  else showToast(r.error || 'Cookie 无效');
}
async function doLogout(){
  await apiPost('/api/logout');
  showToast('已退出登录并清除本地 Cookie');
  lastLoggedIn = false;
  startQr();
  loadPlaylists();
}
async function startQr(){
  clearInterval(qrTimer); clearInterval(qrImgTimer);
  const st = document.getElementById('qrStatus');
  st.className = 'qr-status'; st.textContent = '正在请求' + providerName + '二维码...';
  try{
    const r = await apiGet('/api/qr/create');
    if(!r.ok){ st.textContent = r.error || '二维码获取失败'; return; }
    qrKey = r.key; qrImageMode = !!r.image;
    const img = document.getElementById('qrImg');
    if(qrImageMode){
      // QQ 的二维码由服务端直接给图，并且会自动换码，定时重载即可拿到新码
      img.src = '/api/qr/png?key=' + encodeURIComponent(qrKey) + '&t=' + Date.now();
      qrImgTimer = setInterval(()=>{ img.src = '/api/qr/png?key=' + encodeURIComponent(qrKey) + '&t=' + Date.now(); }, 2000);
    } else {
      img.src = '/api/qr/svg?text=' + encodeURIComponent(r.url) + '&t=' + Date.now();
    }
    st.textContent = '等待手机' + providerName + '扫码...';
    qrTimer = setInterval(pollQr, 1800);
  }catch(e){ st.textContent = '请求失败，请刷新重试'; }
}
async function pollQr(){
  if(!qrKey) return;
  try{
    const r = await apiGet('/api/qr/check?key=' + encodeURIComponent(qrKey));
    const st = document.getElementById('qrStatus');
    if(r.code === 801){ st.className='qr-status'; st.textContent='等待手机' + providerName + '扫码...'; }
    else if(r.code === 802){ st.className='qr-status warn'; st.textContent='已扫码' + (r.nickname?('（'+r.nickname+'）'):'') + '，请在手机点击确认登录'; }
    else if(r.code === 803){
      clearInterval(qrTimer); clearInterval(qrImgTimer); qrKey='';
      st.className='qr-status ok'; st.textContent='登录成功！Cookie 已保存，正在加载你的歌单...';
      showToast('扫码登录成功，Cookie 已永久保存！');
      setTimeout(()=>{ refreshState(); loadPlaylists(); }, 600);
    } else if(r.code === 800){
      if(qrImageMode){ st.className='qr-status'; st.textContent='二维码已自动刷新，请重新扫码'; return; }
      clearInterval(qrTimer); qrKey='';
      st.className='qr-status warn'; st.textContent='二维码已过期，请点击「刷新二维码」';
    }
  }catch(e){}
}
function switchTab(name){
  ['queue','search','settings'].forEach(t=>{
    document.getElementById('pane'+t[0].toUpperCase()+t.slice(1)).style.display = t===name ? 'block' : 'none';
    document.getElementById('tab'+t[0].toUpperCase()+t.slice(1)).classList.toggle('active', t===name);
  });
}
async function loadPlaylists(){
  try{
    const pls = await apiGet('/api/playlists');
    const sig = JSON.stringify(pls.map(p=>p.id+p.name));
    if(sig === lastPlSig) return;
    lastPlSig = sig;
    document.getElementById('plCount').textContent = pls.length + ' 个';
    const box = document.getElementById('plList');
    box.innerHTML = '';
    pls.forEach(p=>{
      const d = document.createElement('div');
      d.className = 'pl-item';
      d.dataset.id = p.id;
      d.innerHTML = `<span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${esc(p.name)}</span><span class="cnt">${p.trackCount?p.trackCount+'首':''}</span>`;
      d.onclick = async ()=>{
        showToast('正在加载：' + p.name);
        qPage = 0; lastQueueSig = '';
        await apiPost('/api/playlist/load', {id: p.id, play: true});
        switchTab('queue');
        setTimeout(loadQueue, 900);
      };
      box.appendChild(d);
    });
  }catch(e){}
}
async function loadQueue(){
  try{
    const q = await apiGet('/api/queue?offset=' + (qPage*qPageSize) + '&limit=' + qPageSize);
    qTotal = q.total || 0;
    const pages = queuePageCount();
    if(qPage > pages - 1){ qPage = pages - 1; return loadQueue(); }
    const sig = q.currentIndex + ':' + qPage + ':' + qTotal + ':' + q.tracks.map(t=>t.sid||t.id).join(',');
    if(sig === lastQueueSig) return;
    lastQueueSig = sig;
    const box = document.getElementById('trackList');
    box.innerHTML = '';
    const base = q.offset || 0;
    q.tracks.forEach((t, i)=>{
      const gi = base + i;               // 全局序号，点击/高亮都用它
      const d = document.createElement('div');
      d.className = 'track' + (gi === q.currentIndex ? ' active' : '');
      d.innerHTML = `<div class="idx">${gi===q.currentIndex?'▶':(gi+1)}</div><div class="t-name">${esc(t.title)}</div><div class="t-art">${esc(t.artist)}</div><div class="t-dur">${fmtMs(t.durationMs)}</div>`;
      d.onclick = ()=>apiPost('/api/track/select', {index: gi});
      box.appendChild(d);
    });
    document.getElementById('pageInfo').textContent = '第 ' + (qPage+1) + ' / ' + pages + ' 页';
    document.getElementById('btnPrevPage').disabled = qPage <= 0;
    document.getElementById('btnNextPage').disabled = qPage >= pages - 1;
  }catch(e){}
}
async function doSearch(){
  const q = document.getElementById('searchInput').value.trim();
  if(!q) return;
  const box = document.getElementById('searchList');
  box.innerHTML = '<div style="padding:14px;color:var(--muted)">正在搜索...</div>';
  const r = await apiGet('/api/search?q=' + encodeURIComponent(q));
  box.innerHTML = '';
  if(!r.tracks || !r.tracks.length){ box.innerHTML = '<div style="padding:14px;color:var(--muted)">未找到匹配歌曲</div>'; return; }
  r.tracks.forEach((t, i)=>{
    const d = document.createElement('div');
    d.className = 'track';
    d.innerHTML = `<div class="idx">${i+1}</div><div class="t-name">${esc(t.title)}</div><div class="t-art">${esc(t.artist)}</div><div class="t-dur">${fmtMs(t.durationMs)}</div>`;
    d.onclick = async ()=>{
      showToast('正在播放：' + t.title);
      await apiPost('/api/track/play', t);
      switchTab('queue');
      setTimeout(loadQueue, 700);
    };
    box.appendChild(d);
  });
}
function onVolInput(v){
  document.getElementById('volTxt').textContent = v + '%';
  clearTimeout(volDebounce);
  volDebounce = setTimeout(()=>apiPost('/api/volume', {volume: parseInt(v,10)}), 120);
}
function fmtBytes(n){
  n = Number(n) || 0;
  if(n >= 1073741824) return (n/1073741824).toFixed(2) + ' GB';
  if(n >= 1048576) return (n/1048576).toFixed(1) + ' MB';
  if(n >= 1024) return Math.round(n/1024) + ' KB';
  return n + ' B';
}
async function refreshCache(){
  try{
    const c = await apiGet('/api/cache');
    document.getElementById('cacheTotal').textContent = fmtBytes(c.totalBytes);
    document.getElementById('cacheArt').textContent = fmtBytes(c.artBytes);
    document.getElementById('cacheAudio').textContent = fmtBytes(c.audioBytes);
  }catch(e){}
}
async function clearCacheNow(){
  if(!confirm('确定清空所有缓存（封面 + 音频）吗？\n正在播放的这首不会被删除。')) return;
  const btn = document.getElementById('btnClearCache');
  btn.disabled = true; btn.textContent = '清理中…';
  try{
    const r = await apiPost('/api/cache/clear', {});
    showToast('已清空缓存，释放 ' + fmtBytes(r.freedBytes||0));
    await refreshCache();
  }catch(e){ showToast('清理失败'); }
  btn.disabled = false; btn.textContent = '清空所有缓存';
}
// ---- 热键 ----
function vkName(vk){
  if(vk>=112&&vk<=135) return 'F'+(vk-111);
  if((vk>=65&&vk<=90)||(vk>=48&&vk<=57)) return String.fromCharCode(vk);
  if(vk>=96&&vk<=105) return '小键盘'+(vk-96);
  const m={37:'←',38:'↑',39:'→',40:'↓',32:'空格',9:'Tab',13:'回车',8:'退格',45:'Insert',46:'Delete',36:'Home',35:'End',33:'PageUp',34:'PageDown',192:'`',189:'-',187:'=',219:'[',221:']',220:'\\',186:';',222:"'",188:',',190:'.',191:'/'};
  return m[vk]||('VK_'+vk);
}
function hkName(vk,mod){
  let s='';
  if(mod&2) s+='Ctrl+';
  if(mod&1) s+='Alt+';
  if(mod&4) s+='Shift+';
  return s+vkName(vk);
}
const HK_FIELDS={menu:['hkMenuVk','hkMenuMod','hkMenuName'],play:['hkPlayVk','hkPlayMod','hkPlayName'],next:['hkNextVk','hkNextMod','hkNextName'],prev:['hkPrevVk','hkPrevMod','hkPrevName']};
const HK_DEFAULT={hkMenuVk:116,hkMenuMod:0,hkPlayVk:80,hkPlayMod:1,hkNextVk:39,hkNextMod:1,hkPrevVk:37,hkPrevMod:1};
let hkCapture=null;
function syncHkLabels(c){
  for(const k in HK_FIELDS){
    const f=HK_FIELDS[k], el=document.getElementById(f[2]);
    if(el && c[f[0]]!==undefined) el.textContent=hkName(c[f[0]],c[f[1]]||0);
  }
}
function captureHotkey(which,btn){
  if(hkCapture) hkCapture.btn.textContent='设置';
  hkCapture={which:which,btn:btn};
  btn.textContent='按下新键…';
  showToast('请按下要绑定的键，Esc 取消');
}
document.addEventListener('keydown',async function(e){
  if(!hkCapture) return;
  e.preventDefault(); e.stopPropagation();
  if(e.key==='Escape'){ hkCapture.btn.textContent='设置'; hkCapture=null; return; }
  if(['Alt','Control','Shift','Meta','CapsLock'].indexOf(e.key)>=0) return;
  const vk=e.keyCode;
  if(vk===13||vk===8||vk===27){ showToast('回车 / 退格 / Esc 保留给菜单，请换一个键'); return; }
  const mod=(e.altKey?1:0)|(e.ctrlKey?2:0)|(e.shiftKey?4:0);
  const f=HK_FIELDS[hkCapture.which], btn=hkCapture.btn;
  hkCapture=null; btn.textContent='设置';
  const body={}; body[f[0]]=vk; body[f[1]]=mod;
  await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  document.getElementById(f[2]).textContent=hkName(vk,mod);
  showToast('热键已更新：'+hkName(vk,mod));
},true);
async function resetHotkeys(){
  await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(HK_DEFAULT)});
  syncHkLabels(HK_DEFAULT);
  showToast('热键已恢复默认');
}

function syncLyricGroups(){
  const mEl = document.getElementById('cfgLyricMode');
  if(!mEl) return;
  const m = parseInt(mEl.value,10);
  document.getElementById('grpCardLyric').style.display  = (m === 1) ? 'contents' : 'none';
  document.getElementById('grpPanelLyric').style.display = (m === 2) ? 'contents' : 'none';
  document.getElementById('grpLyricTrans').style.display  = (m !== 0) ? 'contents' : 'none';
}
// 组合键里用到扳机时，把「油门/刹车」的提醒显示出来
function syncPadTrigHint(){
  const m = parseInt(document.getElementById('cfgPadMod').value,10);
  const k = parseInt(document.getElementById('cfgPadKey').value,10);
  const trig = (m === 13 || m === 14 || k === 13 || k === 14);
  document.getElementById('padTrigHint').style.display = trig ? 'block' : 'none';
}
async function saveCfg(){
  // 单键不能是 A / B / 十字键——菜单里要用它们，绑成单键后菜单就没法操作了，自动补一个肩键
  const pm0 = parseInt(document.getElementById('cfgPadMod').value,10);
  const pk0 = parseInt(document.getElementById('cfgPadKey').value,10);
  if (pm0 === 0 && pk0 >= 1 && pk0 <= 6) {
    document.getElementById('cfgPadMod').value = '10';
    showToast('这个键菜单里要用，已自动加上 RB 作为修饰键');
    syncPadTrigHint();
  }
  const cfg = {
    enabled: document.getElementById('cfgEnabled').value === '1',
    triggerMode: parseInt(document.getElementById('cfgTrigger').value,10),
    pauseOnExit: document.getElementById('cfgPauseExit').value === '1',
    playMode: parseInt(document.getElementById('cfgPlayMode').value,10),
    quality: parseInt(document.getElementById('cfgQuality').value,10),
    padMode: parseInt(document.getElementById('cfgPad').value,10),
    padMenuMod: parseInt(document.getElementById('cfgPadMod').value,10),
    padMenuKey: parseInt(document.getElementById('cfgPadKey').value,10),
    cardMode: parseInt(document.getElementById('cfgCardMode').value,10),
    cardPos: parseInt(document.getElementById('cfgCardPos').value,10),
    cardSize: parseInt(document.getElementById('cfgCardSize').value,10),
    lyricMode: parseInt(document.getElementById('cfgLyricMode').value,10),
    lyricAlignCard: parseInt(document.getElementById('cfgLyricAlignCard').value,10),
    lyricFontSizeCard: parseInt(document.getElementById('cfgLyricFontCard').value,10),
    lyricAlignPanel: parseInt(document.getElementById('cfgLyricAlignPanel').value,10),
    lyricFontSizePanel: parseInt(document.getElementById('cfgLyricFontPanel').value,10),
    lyricCardPos: parseInt(document.getElementById('cfgLyricCardPos').value,10),
    lyricTranslate: document.getElementById('cfgLyricTrans').value === '1',
    lyricPos: parseInt(document.getElementById('cfgLyricPos').value,10),
    lyricSize: parseInt(document.getElementById('cfgLyricSize').value,10),
    hideInCutscene: document.getElementById('cfgHideCut').value === '1',
    hideWhenPaused: document.getElementById('cfgHidePause').value === '1',
  };
  await apiPost('/api/config', cfg);
  showToast('设置已保存并同步到游戏');
}
function esc(s){ return String(s||'').replace(/[&<>"']/g, c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c])); }
async function refreshState(){
  try{
    const s = await apiGet('/api/state');
    // 版本标识（由后端注入，避免前后端版本漂移）
    if(s.version){ document.getElementById('verTag').textContent = s.version; }
    if(s.forkLabel){ document.getElementById('forkTag').textContent = s.forkLabel; }
    if(s.maintainer){ document.getElementById('maintTag').textContent = s.maintainer; }
    if(typeof s.provider === 'number' && s.provider !== curProvider){ curProvider = s.provider; applyProviderUi(); }
    // Account
    const acc = s.account || {};
    document.getElementById('loginCard').style.display = acc.loggedIn ? 'none' : 'block';
    document.getElementById('btnLogout').style.display = acc.loggedIn ? 'inline-block' : 'none';
    const av = document.getElementById('accAvatar');
    if(acc.loggedIn && acc.avatarUrl){ av.src = acc.avatarUrl; av.style.display='block'; } else av.style.display='none';
    document.getElementById('accName').textContent = acc.loggedIn ? (acc.nickname + (acc.vipType>0?' [VIP]':'')) : '未登录（游客试听）';
    if(lastLoggedIn !== acc.loggedIn){
      lastLoggedIn = acc.loggedIn;
      if(!acc.loggedIn) startQr();
      else { clearInterval(qrTimer); qrKey=''; }
      loadPlaylists();
    }
    // Car status
    document.getElementById('carDot').className = 'dot ' + (s.inCar ? 'on' : '');
    document.getElementById('gameRadio').textContent = s.gameRadioText || '独立控制台模式';
    // Track & player bar
    document.getElementById('statusHint').textContent = s.statusHint || '';
    document.getElementById('queueHeader').textContent = (s.currentPlaylistName || '未加载歌单') + ' · 共 ' + (s.queueSize||0) + ' 首' + ((s.queueSize||0) > qPageSize ? '（每页 ' + qPageSize + ' 首）' : '');
    document.getElementById('btnPlay').textContent = s.playing ? '⏸' : '▶';
    if(s.hasTrack && s.currentTrack){
      document.getElementById('nowTitle').textContent = s.currentTrack.title || '未知曲目';
      document.getElementById('nowArtist').textContent = s.currentTrack.artist || '未知歌手';
      const curSid = s.currentTrack.sid || String(s.currentTrack.id);
      if(curSid !== lastTrackId){
        lastTrackId = curSid;
        const cov = document.getElementById('nowCover');
        cov.style.opacity = 1;
        cov.src = s.currentTrack.coverUrl ? (s.currentTrack.coverUrl + '?param=120y120') : ('/api/cover?t=' + Date.now());
        // 切歌时若当前曲目在别的页，自动翻过去跟随（手动翻页时不受影响）
        if(s.currentIndex >= 0){
          const p = Math.floor(s.currentIndex / qPageSize);
          if(p !== qPage && p < queuePageCount()){ qPage = p; lastQueueSig = ''; }
        }
        loadQueue();
      }
    }
    const pct = s.durMs > 0 ? Math.min(100, Math.max(0, (s.posMs / s.durMs)*100)) : 0;
    document.getElementById('progFill').style.width = pct.toFixed(1) + '%';
    document.getElementById('posTxt').textContent = fmtMs(s.posMs);
    document.getElementById('durTxt').textContent = fmtMs(s.durMs);
    // Highlight active playlist
    document.querySelectorAll('.pl-item').forEach(el=>el.classList.toggle('active', el.dataset.id === s.currentPlaylistId));
    // Sync config once / volume
    if(s.config){
      if(!cfgLoaded){
        cfgLoaded = true;
        document.getElementById('cfgEnabled').value = s.config.enabled ? '1' : '0';
        document.getElementById('cfgTrigger').value = String(s.config.triggerMode);
        document.getElementById('cfgPauseExit').value = s.config.pauseOnExit ? '1' : '0';
        document.getElementById('cfgPlayMode').value = String(s.config.playMode);
        document.getElementById('cfgQuality').value = String(s.config.quality);
        document.getElementById('cfgPad').value = String(s.config.padMode);
        document.getElementById('cfgPadMod').value = String(s.config.padMenuMod);
        document.getElementById('cfgPadKey').value = String(s.config.padMenuKey);
        syncPadTrigHint();
        document.getElementById('cfgCardMode').value = String(s.config.cardMode);
        document.getElementById('cfgCardPos').value = String(s.config.cardPos);
        document.getElementById('cfgCardSize').value = String(s.config.cardSize);
        document.getElementById('cfgLyricMode').value = String(s.config.lyricMode);
        document.getElementById('cfgLyricAlignCard').value = String(s.config.lyricAlignCard);
        document.getElementById('cfgLyricFontCard').value = String(s.config.lyricFontSizeCard);
        document.getElementById('cfgLyricFontCardVal').textContent = s.config.lyricFontSizeCard + '%';
        document.getElementById('cfgLyricAlignPanel').value = String(s.config.lyricAlignPanel);
        document.getElementById('cfgLyricFontPanel').value = String(s.config.lyricFontSizePanel);
        document.getElementById('cfgLyricFontPanelVal').textContent = s.config.lyricFontSizePanel + '%';
        document.getElementById('cfgLyricCardPos').value = String(s.config.lyricCardPos);
        document.getElementById('cfgLyricTrans').value = s.config.lyricTranslate ? '1' : '0';
        document.getElementById('cfgLyricPos').value = String(s.config.lyricPos);
        document.getElementById('cfgLyricSize').value = String(s.config.lyricSize);
        document.getElementById('cfgHideCut').value = s.config.hideInCutscene ? '1' : '0';
        document.getElementById('cfgHidePause').value = s.config.hideWhenPaused ? '1' : '0';
        document.getElementById('cfgLyricSizeVal').textContent = s.config.lyricSize + '%';
        document.getElementById('cfgSizeVal').textContent = s.config.cardSize + '%';
        syncHkLabels(s.config);
        syncLyricGroups();
      }
      if(document.activeElement !== document.getElementById('volRange')){
        document.getElementById('volRange').value = s.config.volume;
        document.getElementById('volTxt').textContent = s.config.volume + '%';
      }
    }
  }catch(e){}
}
applyProviderUi(); refreshState(); loadPlaylists(); loadQueue(); syncLyricGroups(); refreshCache();
setInterval(refreshState, 1000);
setInterval(loadQueue, 4000);
</script>
</body>
</html>
)HTML";

}  // namespace radio
