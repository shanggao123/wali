#ifndef WALI_LAN_OTA_PAGE_H_
#define WALI_LAN_OTA_PAGE_H_

static constexpr char kWaliLanOtaPage[] = R"html(<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>瓦力主板升级</title>
  <style>
    body{font-family:system-ui,sans-serif;max-width:480px;margin:40px auto;padding:0 16px;color:#17202a}
    h1{font-size:1.5rem}p{line-height:1.5}button,input{font:inherit}
    button{padding:10px 18px;margin:8px 0;cursor:pointer}
    input{box-sizing:border-box;width:100%;padding:10px;margin:6px 0 12px}
    #pin{max-width:180px;letter-spacing:.2em}progress{width:100%;height:18px}
    #message{min-height:2em;white-space:pre-wrap}
  </style>
</head>
<body>
  <p><a href="/servo">舵机控制与校准 →</a></p>
  <p><a href="/motor">电机 PWM 调试 →</a></p>
  <h1>瓦力主板升级</h1>
  <p id="current">正在读取主板状态…</p>
  <p>升级会重启主板。请先让机器人停止运动，并保持供电稳定。</p>
  <label for="file">选择主板固件 xiaozhi.bin</label>
  <input id="file" type="file" accept=".bin,application/octet-stream">
  <button id="prepare">获取验证码</button>
  <p>验证码会显示在主屏和主板串口日志中，有效期两分钟。</p>
  <label for="pin">六位验证码</label>
  <input id="pin" type="text" inputmode="numeric" maxlength="6" autocomplete="off">
  <br><button id="upload">上传并升级</button>
  <progress id="progress" max="100" value="0"></progress>
  <p id="message"></p>
  <hr><h2>接入云端管理</h2>
  <p>在服务器管理页添加这台主板后，将设备 ID 与 Token 填入。使用上面的六位验证码授权保存。</p>
  <input id="cloudId" placeholder="设备 ID" maxlength="64" autocomplete="off">
  <input id="cloudToken" placeholder="设备 Token" type="password" maxlength="95" autocomplete="new-password">
  <button id="cloudSave" type="button">保存云端身份</button>
  <script>
    const $=id=>document.getElementById(id);
    const root='/wali/ota';
    $('cloudSave').onclick=async()=>{try{const r=await fetch('/wali/cloud/config',{method:'POST',headers:{'Content-Type':'application/json','X-Wali-Pin':$('pin').value},body:JSON.stringify({device_id:$('cloudId').value,token:$('cloudToken').value})});if(!r.ok)throw Error(await r.text());$('cloudToken').value='';$('message').textContent='云端身份已保存，设备将自动接入';}catch(e){$('message').textContent=e.message}};
    let before=null;
    async function status(){
      const response=await fetch(root+'/status',{cache:'no-store'});
      if(!response.ok)throw Error('无法读取主板状态');
      return response.json();
    }
    async function refresh(){
      try{
        const s=await status();
        $('current').textContent='主板 '+s.board+' · '+s.version+' · '+s.partition+
          ' · '+s.ota_state+' · '+s.sha;
        return s;
      }catch(e){$('current').textContent=e.message;throw e;}
    }
    refresh().catch(()=>{});
    $('prepare').onclick=async()=>{
      try{
        $('message').textContent='正在请求验证码…';
        const response=await fetch(root+'/prepare',{method:'POST',body:'{}'});
        if(!response.ok)throw Error((await response.json()).error||'请求失败');
        $('message').textContent='请查看主屏或串口日志，然后输入六位验证码。';
      }catch(e){$('message').textContent=e.message;}
    };
    $('upload').onclick=async()=>{
      const file=$('file').files[0],pin=$('pin').value.trim();
      if(!file||!/^[0-9]{6}$/.test(pin)){
        $('message').textContent='请先选择 .bin 固件并输入六位验证码。';return;
      }
      try{before=await refresh();}catch(e){return;}
      $('upload').disabled=true;$('progress').value=0;
      $('message').textContent='正在上传固件…';
      const xhr=new XMLHttpRequest();
      xhr.open('POST',root+'/upload');
      xhr.setRequestHeader('X-Wali-Pin',pin);
      xhr.setRequestHeader('Content-Type','application/octet-stream');
      xhr.upload.onprogress=e=>{
        if(e.lengthComputable)$('progress').value=Math.round(e.loaded*100/e.total);
      };
      xhr.onerror=()=>{ $('message').textContent='连接中断，请检查主板状态。';$('upload').disabled=false; };
      xhr.onload=async()=>{
        if(xhr.status!==202){
          let detail=xhr.responseText;
          try{detail=JSON.parse(detail).error||detail;}catch(e){}
          $('message').textContent='升级失败：'+detail;$('upload').disabled=false;return;
        }
        $('message').textContent='固件已写入，等待主板重启和验证…';
        for(let i=0;i<80;i++){
          await new Promise(resolve=>setTimeout(resolve,3000));
          try{
            const now=await status();
            if(now.upgrade_phase==='failed'){
              $('message').textContent='升级未完成：'+now.upgrade_error+'。原固件仍可使用。';
              $('upload').disabled=false;return;
            }
            if(now.partition!==before.partition&&now.ota_state==='valid'){
              $('message').textContent='升级成功：v'+now.version+' · '+now.sha+' · '+now.partition+'。请检查屏幕、对话和副板通信。';
              await refresh();$('upload').disabled=false;return;
            }
          }catch(e){}
        }
        $('message').textContent='等待超时，请检查主板屏幕或串口日志。';
        $('upload').disabled=false;
      };
      xhr.send(file);
    };
  </script>
</body>
</html>)html";

#endif  // WALI_LAN_OTA_PAGE_H_
