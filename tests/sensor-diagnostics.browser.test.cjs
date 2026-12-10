const {chromium}=require('playwright'),fs=require('fs'),assert=require('node:assert/strict'),path=require('path'),root=path.resolve(__dirname,'..');
(async()=>{const browser=await chromium.launch({executablePath:'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',headless:true});try{
 const page=await browser.newPage({viewport:{width:1100,height:1000}}),errors=[];page.on('pageerror',e=>errors.push(e.message));
 const html=fs.readFileSync(root+'/index.html','utf8').replace(/<script\b[^>]*>[\s\S]*?<\/script>/gi,'').replace(/<link\b[^>]*>/gi,'');
 await page.route('http://sensor.test/**',r=>r.fulfill({contentType:'text/html',body:html}));await page.goto('http://sensor.test/');
 await page.addStyleTag({content:fs.readFileSync(root+'/style.css','utf8')});
 await page.evaluate(()=>{
  document.querySelectorAll('[data-view-panel]').forEach(n=>n.classList.remove('active'));document.querySelector('[data-view-panel="hardware"]').classList.add('active');document.getElementById('appLayout').hidden=false;document.getElementById('authGate').hidden=true;
  window.user='owner';window.controller='192.168.1.25';window.GrowAuth={getUser:()=>({id:user})};
  window.report={schemaVersion:1,firmware:'2.6.24-sensor-incidents',bootId:123,uptimeMs:20000,epoch:1800000000,powerCycleSupported:false,incidents:[{id:1,sensor:1,pin:'D15',startedAtMs:18000,startedEpoch:1799999998,recovered:false,hadPriorReading:true,failures:1,readerRestarts:0,firstError:'response_high_timeout',lastError:'response_high_timeout',heap:17000,wifiStatus:3,rssi:-55,before:[{kind:2,subject:3,value:0,atMs:16000}]}]};
  window.GrowDevice={isEnabled:()=>true,address:()=>controller,getSensorIncidents:async()=>report};
 });
 await page.addScriptTag({content:fs.readFileSync(root+'/sensor-diagnostics.js','utf8')});await page.evaluate(()=>SensorDiagnostics.refresh(true));
 await page.locator('.sensor-incident summary').click();
 assert.match(await page.locator('#sensorIncidentList').innerText(),/Sensor 1 · D15/);assert.match(await page.locator('#sensorIncidentList').innerText(),/2.0 s antes: Relé 3: orden de apagado/);
 assert.doesNotMatch(await page.locator('#sensorIncidentList').innerText(),/causó|provocó/);
 await page.evaluate(()=>{report.incidents[0].recovered=true;report.incidents[0].recoveredAtMs=20000;report.incidents[0].readerRestarts=1;});await page.evaluate(()=>SensorDiagnostics.refresh(true));
 assert.equal(await page.locator('.sensor-incident').count(),1);assert.match(await page.locator('#sensorIncidentList').innerText(),/Lectura recuperada/);
 const downloadPromise=page.waitForEvent('download');await page.locator('#downloadSensorIncidents').click();const download=await downloadPromise;const exported=JSON.parse(fs.readFileSync(await download.path(),'utf8'));assert.equal(exported.archive.length,1);assert.equal(exported.latest.powerCycleSupported,false);
 // New boot retains browser archive and does not overwrite the same incident number.
 await page.evaluate(()=>{report.bootId=124;report.incidents[0].recovered=false;});await page.evaluate(()=>SensorDiagnostics.refresh(true));assert.equal(await page.locator('.sensor-incident').count(),2);
 // Account/controller isolation prevents another scope seeing these records.
 await page.evaluate(()=>{user='another';report.incidents=[];});await page.evaluate(()=>SensorDiagnostics.refresh(true));assert.equal(await page.locator('.sensor-incident').count(),0);
 await page.evaluate(()=>{user='owner';controller='other-controller';});await page.evaluate(()=>SensorDiagnostics.refresh(true));assert.equal(await page.locator('.sensor-incident').count(),0);
 await page.evaluate(()=>{controller='192.168.1.25';});await page.evaluate(()=>SensorDiagnostics.refresh(true));assert.equal(await page.locator('.sensor-incident').count(),2);
 if(process.env.SENSOR_LOG_SCREENSHOT)await page.locator('.sensor-incident-panel').screenshot({path:process.env.SENSOR_LOG_SCREENSHOT});
 assert.deepEqual(errors,[]);console.log('Incident UI: prior relay event, recovery, download, reboot archive and account/controller isolation passed');
}finally{await browser.close()}})().catch(e=>{console.error(e);process.exitCode=1});
