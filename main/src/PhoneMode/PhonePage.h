#ifndef BUTTERBOT_FIRMWARE_PHONEPAGE_H
#define BUTTERBOT_FIRMWARE_PHONEPAGE_H

// Web pages served to the phone in Phone Mode. Kept small: everything is inline, no outside files.

static const char PhoneControlPage[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>Butter Bot</title>
<style>
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;background:#101418;color:#e8f2e0;font-family:system-ui,sans-serif;touch-action:none;user-select:none}
header{display:flex;justify-content:space-between;align-items:center;padding:10px 14px;background:#182028}
h1{font-size:18px;margin:0;color:#97e64f}
#st{font-size:13px;color:#a9b8a0}
#camwrap{position:relative;width:100%;aspect-ratio:4/3;background:#000}
#cam{width:100%;height:100%;object-fit:contain;display:block;image-rendering:auto}
#warn{position:absolute;left:8px;top:8px;background:#c0392b;color:#fff;padding:4px 10px;border-radius:6px;font-size:14px;display:none}
#fps{position:absolute;right:8px;top:8px;background:#0008;padding:2px 8px;border-radius:6px;font-size:12px}
#pad{display:flex;justify-content:center;padding:14px 0}
#joy{width:200px;height:200px;border-radius:50%;background:#1c262e;border:3px solid #2f3e48;position:relative;touch-action:none}
#knob{width:80px;height:80px;border-radius:50%;background:#97e64f;position:absolute;left:60px;top:60px;box-shadow:0 2px 10px #0008}
.row{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;padding:0 12px 8px}
button{font-size:16px;padding:14px 6px;border:0;border-radius:10px;background:#2a3640;color:#e8f2e0}
button:active{background:#3c4d5a}
.stop{background:#c0392b}
.exit{background:#5a4a2a}
#say{display:flex;gap:8px;padding:0 12px 16px}
#say input{flex:1;font-size:16px;padding:12px;border-radius:10px;border:0;background:#1c262e;color:#fff}
</style></head><body>
<header><h1>Butter Bot</h1><span id="st">connecting...</span></header>
<div id="camwrap"><img id="cam" alt=""><div id="warn"></div><div id="fps"></div></div>
<div id="pad"><div id="joy"><div id="knob"></div></div></div>
<div class="row">
<button onclick="act('joke')">Joke</button>
<button onclick="act('fact')">Fact</button>
<button onclick="act('butter')">Pass Butter</button>
<button onclick="act('dance')">Dance</button>
<button onclick="snap()">Photo</button>
<button class="stop" onclick="act('stop')">STOP</button>
</div>
<div id="snapbox" style="display:none;padding:0 12px 12px"><a id="snaplink" download="butterbot.jpg"><img id="snapimg" style="width:100%;border-radius:8px"></a>
<div style="font-size:13px;color:#a9b8a0;padding-top:4px">Tap the photo to save it. Press and hold to share.</div></div>
<div id="say"><input id="txt" maxlength="200" placeholder="Make him say..."><button onclick="say()">Say</button></div>
<div class="row"><button onclick="location.href='/wifi'">Wi-Fi</button>
<button onclick="act('sound')">Beep</button>
<button class="exit" onclick="if(confirm('Turn off Phone Mode?'))act('exit')">Exit</button></div>
<script>
const cam=document.getElementById('cam'),st=document.getElementById('st'),warn=document.getElementById('warn'),fpsEl=document.getElementById('fps');
let frames=0,lastUrl=null;
async function loop(){
  for(;;){
    try{
      const r=await fetch('/frame.jpg?t='+Date.now(),{cache:'no-store'});
      if(r.status==200){const b=await r.blob();const u=URL.createObjectURL(b);cam.src=u;if(lastUrl)URL.revokeObjectURL(lastUrl);lastUrl=u;frames++;}
      else await new Promise(z=>setTimeout(z,150));
    }catch(e){st.textContent='lost connection';await new Promise(z=>setTimeout(z,1000));}
  }
}
setInterval(()=>{fpsEl.textContent=frames+' fps';frames=0;},1000);
async function status(){
  try{const r=await fetch('/status');const j=await r.json();st.textContent=j.text;
    if(j.warn){warn.textContent=j.warn;warn.style.display='block';}else warn.style.display='none';}
  catch(e){st.textContent='lost connection';}
}
setInterval(status,1500);status();
function act(a){fetch('/act?do='+a).catch(()=>{});if(a=='exit')st.textContent='Phone Mode off';}
function say(){const t=document.getElementById('txt');if(!t.value)return;fetch('/say',{method:'POST',body:t.value}).catch(()=>{});t.value='';}
// Joystick: sends x,y in [-100,100] ten times a second while held (robot stops if it hears nothing for 0.4 s)
const joy=document.getElementById('joy'),knob=document.getElementById('knob');
let jx=0,jy=0,held=false,pid=null;
function setKnob(dx,dy){knob.style.left=(60+dx)+'px';knob.style.top=(60+dy)+'px';}
function move(e){const r=joy.getBoundingClientRect();let dx=e.clientX-(r.left+r.width/2),dy=e.clientY-(r.top+r.height/2);
  const m=70,d=Math.hypot(dx,dy);if(d>m){dx*=m/d;dy*=m/d;}setKnob(dx,dy);jx=Math.round(dx/m*100);jy=Math.round(-dy/m*100);}
joy.addEventListener('pointerdown',e=>{held=true;pid=e.pointerId;joy.setPointerCapture(pid);move(e);send();});
joy.addEventListener('pointermove',e=>{if(held&&e.pointerId==pid)move(e);});
function release(){held=false;jx=0;jy=0;setKnob(0,0);send();}
joy.addEventListener('pointerup',release);joy.addEventListener('pointercancel',release);
let busy=false;
function send(){if(busy)return;busy=true;fetch('/drive?x='+jx+'&y='+jy).catch(()=>{}).finally(()=>{busy=false;});}
setInterval(()=>{if(held)send();},100);
document.addEventListener('visibilitychange',()=>{if(document.hidden)release();});
async function snap(){
  st.textContent='taking photo...';
  try{const r=await fetch('/snap.jpg?t='+Date.now(),{cache:'no-store'});
    if(r.status!=200)throw 0;
    const u=URL.createObjectURL(await r.blob());
    document.getElementById('snapimg').src=u;const a=document.getElementById('snaplink');a.href=u;
    a.download='butterbot-'+new Date().toISOString().slice(0,19).replace(/[:T]/g,'-')+'.jpg';
    document.getElementById('snapbox').style.display='block';st.textContent='photo ready';
  }catch(e){st.textContent='photo failed';}
}
loop();
</script></body></html>)HTML";

static const char PhoneSetupPage[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Butter Bot Wi-Fi</title>
<style>
body{margin:0;background:#101418;color:#e8f2e0;font-family:system-ui,sans-serif;padding:20px}
h1{color:#97e64f;font-size:22px}
label{display:block;margin:16px 0 6px}
input{width:100%;font-size:18px;padding:12px;border-radius:10px;border:0;background:#1c262e;color:#fff;box-sizing:border-box}
button{width:100%;margin-top:22px;font-size:18px;padding:14px;border:0;border-radius:10px;background:#97e64f;color:#101418;font-weight:bold}
p{color:#a9b8a0;line-height:1.4}
a{color:#97e64f}
.net{display:block;width:100%;margin:6px 0;padding:12px;font-size:17px;text-align:left;background:#1c262e;color:#fff;border:1px solid #2e3b45;border-radius:10px;font-weight:normal}
.msg{background:#4a1d1d;color:#ffd6d6;padding:12px;border-radius:10px}
</style></head><body>
<h1>Butter Bot Wi-Fi</h1>
<!--MSG-->
<p>Tap your trailer Wi-Fi below (or type the name exactly - capital letters count), then type the password.</p>
<!--NEARBY-->
<form method="POST" action="/wifi">
<label>Wi-Fi name</label><input id="ssid" name="ssid" maxlength="32" autocapitalize="off" autocorrect="off" required>
<label>Password</label><input name="pass" type="password" maxlength="64">
<button type="submit">Save</button>
</form>
<script>function pick(b){document.getElementById('ssid').value=b.textContent;document.querySelector('input[name=pass]').focus();}</script>
<p>After you save, Butter Bot joins that Wi-Fi and says his new address out loud. Switch your phone back to the same Wi-Fi and type that address into Chrome.</p>
<p><a href="/">Back</a></p>
</body></html>)HTML";

static const char PhoneSavedPage[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<style>body{margin:0;background:#101418;color:#e8f2e0;font-family:system-ui,sans-serif;padding:20px}h1{color:#97e64f}</style>
</head><body><h1>Saved!</h1>
<p>Butter Bot is joining your Wi-Fi now. Listen for him to say his address, then put your phone back on the same Wi-Fi and open that address in Chrome.</p>
</body></html>)HTML";

#endif //BUTTERBOT_FIRMWARE_PHONEPAGE_H
