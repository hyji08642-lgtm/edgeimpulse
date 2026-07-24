param(
  [string]$Port = "COM5"
)

$ErrorActionPreference = "Stop"

# Open serial port
$sp = New-Object System.IO.Ports.SerialPort($Port, 115200)
$sp.ReadTimeout = 10000
$sp.WriteTimeout = 5000
$sp.DtrEnable = $true
$sp.RtsEnable = $true
$sp.Open()
Start-Sleep -Milliseconds 500
while ($sp.BytesToRead -gt 0) { $sp.ReadExisting() | Out-Null }
Write-Host "Serial connected: $Port" -ForegroundColor Cyan

# HTTP listener
$listener = New-Object System.Net.HttpListener
$listener.Prefixes.Add("http://localhost:8080/")
$listener.Start()
Write-Host "Dashboard: http://localhost:8080" -ForegroundColor Green
Write-Host "Press Ctrl+C to stop" -ForegroundColor Yellow

$html = @"
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IMU Gesture AI</title>
<style>
*{box-sizing:border-box}
body{background:#0d1117;color:#e6edf3;font-family:system-ui,sans-serif;text-align:center;padding:16px;margin:0}
h1{font-size:22px;margin:0 0 4px;color:#58a6ff}
#sub{font-size:12px;color:#7d8590;margin-bottom:16px}
#cd{font-size:60px;font-weight:bold;padding:24px;margin:10px 0;border-radius:16px;min-height:110px;display:flex;align-items:center;justify-content:center;background:#161b22;border:2px solid #30363d;transition:all .3s}
#cd.go{background:#1a3d1a;border-color:#3fb950;color:#3fb950}
#cd.count{background:#3d2e00;border-color:#d29922;color:#d29922}
#cd.idle{color:#7d8590}
#cd.result{border-width:3px}
#detect-btn{width:100%;max-width:320px;padding:20px;font-size:22px;font-weight:bold;border:none;border-radius:14px;cursor:pointer;color:#fff;background:linear-gradient(135deg,#238636,#2ea043);transition:all .2s;margin:8px 0}
#detect-btn:active{transform:scale(.97)}
#detect-btn:disabled{opacity:0.4;cursor:not-allowed}
#result-box{margin-top:16px;display:none}
#result-box.show{display:block}
#best{font-size:36px;font-weight:bold;margin:8px 0;text-transform:uppercase;letter-spacing:2px}
.bars{max-width:450px;margin:0 auto}
.bar-row{display:flex;align-items:center;gap:12px;margin:8px 0}
.bar-name{width:80px;text-align:right;font-size:15px;font-weight:bold}
.bar-track{flex:1;height:28px;background:#21262d;border-radius:8px;overflow:hidden}
.bar-fill{height:100%;border-radius:8px;transition:width .6s ease;display:flex;align-items:center;justify-content:flex-end;padding-right:10px;font-size:12px;color:#fff;font-weight:bold;min-width:40px}
.bf-c{background:linear-gradient(90deg,#1f6feb,#58a6ff)}
.bf-s{background:linear-gradient(90deg,#da3633,#f85149)}
.bf-w{background:linear-gradient(90deg,#2ea043,#3fb950)}
#timing{font-size:12px;color:#7d8590;margin-top:10px}
#log{margin-top:16px;text-align:left;background:#161b22;border:1px solid #30363d;border-radius:8px;padding:12px;font-family:monospace;font-size:11px;color:#7d8590;max-height:150px;overflow-y:auto}
</style>
</head>
<body>
<h1>IMU Gesture AI</h1>
<div id="sub">Edge Impulse TinyML &mdash; shake / wave / circle &mdash; COM5</div>
<div id="cd" class="idle">Ready</div>
<button id="detect-btn" onclick="detect()">Detect Gesture</button>
<div id="result-box">
  <div id="best"></div>
  <div class="bars" id="bars"></div>
  <div id="timing"></div>
</div>
<div id="log"></div>
<script>
var labels=['circle','shake','wave'];
var colors=['bf-c','bf-s','bf-w'];
var barColors=['#58a6ff','#f85149','#3fb950'];
var barsDiv=document.getElementById('bars');
labels.forEach(function(l,i){
  barsDiv.innerHTML+='<div class="bar-row"><div class="bar-name">'+l+'</div><div class="bar-track"><div class="bar-fill '+colors[i]+'" id="bar-'+i+'" style="width:0%">0%</div></div></div>';
});
var logDiv=document.getElementById('log');
function addLog(msg){
  var t=new Date().toLocaleTimeString();
  logDiv.innerHTML='<div>['+t+'] '+msg+'</div>'+logDiv.innerHTML;
}
function detect(){
  var btn=document.getElementById('detect-btn');
  var cd=document.getElementById('cd');
  var rb=document.getElementById('result-box');
  btn.disabled=true;rb.classList.remove('show');
  cd.className='count';cd.textContent='3';
  addLog('Starting detection...');
  setTimeout(()=>{cd.textContent='2';},600);
  setTimeout(()=>{cd.textContent='1';},1200);
  setTimeout(()=>{
    cd.className='go';cd.textContent='GO!';
    fetch('/detect').then(r=>r.json()).then(d=>{
      if(d.err){cd.className='idle';cd.textContent='Error';addLog('Error: '+d.err);btn.disabled=false;return;}
      var bestIdx=0,bestVal=0;
      for(var i=0;i<d.labels.length;i++){
        if(d.values[i]>bestVal){bestVal=d.values[i];bestIdx=i;}
      }
      cd.className='result';cd.style.color=barColors[bestIdx];cd.style.borderColor=barColors[bestIdx];
      cd.textContent=d.labels[bestIdx].toUpperCase()+'!';
      var best=document.getElementById('best');
      best.textContent=d.labels[bestIdx]+'  '+(bestVal*100).toFixed(1)+'%';
      best.style.color=barColors[bestIdx];
      rb.classList.add('show');
      for(var i=0;i<d.labels.length;i++){
        var bar=document.getElementById('bar-'+i);
        var pct=(d.values[i]*100).toFixed(1);
        bar.style.width=Math.max(pct,3)+'%';
        bar.textContent=pct+'%';
      }
      document.getElementById('timing').textContent='DSP '+d.dsp+'ms  /  Inference '+d.infer+'ms  /  Total '+(d.dsp+d.infer)+'ms';
      addLog('Result: '+d.labels[bestIdx]+' ('+(bestVal*100).toFixed(1)+'%)');
      btn.disabled=false;
    }).catch(e=>{
      cd.className='idle';cd.textContent='Error';
      addLog('Fetch error: '+e);
      btn.disabled=false;
    });
  },1800);
}
addLog('Dashboard ready. Click Detect to start.');
</script>
</body>
</html>
"@

# Route requests
while ($true) {
  $ctx = $listener.GetContext()
  $req = $ctx.Request
  $res = $ctx.Response

  if ($req.Url.LocalPath -eq "/detect") {
    # Trigger inference by sending a char to serial
    try {
      $sp.WriteLine("1")
      # Read lines until we get the result line with "=>"
      $resultLine = $null
      $dsp = 0; $infer = 0
      $deadline = (Get-Date).AddSeconds(15)
      while ((Get-Date) -lt $deadline) {
        $line = $sp.ReadLine()
        Write-Host "  Serial: $line" -ForegroundColor DarkGray
        if ($line -match "=>\s*(\w+)\s+\(([\d.]+)%\)") {
          $resultLine = $line
        }
        if ($line -match "DSP\s+(\d+)\s*ms,\s*Infer\s+(\d+)\s*ms") {
          $dsp = [int]$Matches[1]
          $infer = [int]$Matches[2]
        }
        if ($line -match "Send any char to retry") {
          break
        }
      }

      if ($resultLine) {
        # Parse all values from the line
        $values = @()
        $labels = @("circle","shake","wave")
        foreach ($l in $labels) {
          if ($resultLine -match "${l}:\s*([\d.]+)") {
            $values += [double]$Matches[1]
          }
        }
        $json = "{`"labels`":[`"circle`",`"shake`",`"wave`"],`"values`":[$($values -join ',')],`"dsp`":$dsp,`"infer`":$infer}"
        $buf = [System.Text.Encoding]::UTF8.GetBytes($json)
        $res.ContentType = "application/json"
        $res.OutputStream.Write($buf, 0, $buf.Length)
      } else {
        $buf = [System.Text.Encoding]::UTF8.GetBytes('{"err":"timeout"}')
        $res.ContentType = "application/json"
        $res.OutputStream.Write($buf, 0, $buf.Length)
      }
    } catch {
      $buf = [System.Text.Encoding]::UTF8.GetBytes("{`"err`":`"$($_.Exception.Message)`"}")
      $res.ContentType = "application/json"
      $res.OutputStream.Write($buf, 0, $buf.Length)
    }
  } else {
    $buf = [System.Text.Encoding]::UTF8.GetBytes($html)
    $res.ContentType = "text/html"
    $res.OutputStream.Write($buf, 0, $buf.Length)
  }
  $res.Close()
}
