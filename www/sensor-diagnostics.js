(()=>{'use strict';
const $=id=>document.getElementById(id),esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const errors={none:'Sin error',not_started:'Lector sin iniciar',line_held_low:'DATA permanece en nivel bajo',response_low_timeout:'Tiempo agotado en la respuesta inicial',response_high_timeout:'Tiempo agotado esperando la respuesta del sensor',data_timeout:'Trama de datos incompleta',checksum:'Error de comprobación de datos',out_of_range:'Lectura fuera del rango válido',not_initialized:'Lector no disponible'};
let latest=null,busy=false,lastPoll=0,latestScope='',renderedScope='';
const workspace=()=>globalThis.CultivoRepository?.getCurrentWorkspace?.();
let cloudFetchedAt=0,cloudReceipt=null;
const scope=()=>`growmanager.sensor-incidents.${globalThis.GrowAuth?.getUser?.()?.id||'local'}.${globalThis.GrowDevice?.address?.()||''}.${workspace()?.id||'local'}`;
function merge(prior,report,receivedAt=Date.now()){
 const rows=new Map((Array.isArray(prior)?prior:[]).filter(row=>row?.record&&row.key).map(row=>[row.key,row]));
 for(const record of report.incidents||[]){
  const key=String(report.bootId)+':'+String(record.id),old=rows.get(key);
  if(old&&(old.record.recovered&&!record.recovered||Number(record.failures)<Number(old.record.failures)))continue;
  rows.set(key,{key,bootId:report.bootId,firmware:report.firmware,firstSeenAt:old?.firstSeenAt||receivedAt,receivedAt,uptimeMs:report.uptimeMs,epoch:report.epoch,record});
 }
 return [...rows.values()].sort((a,b)=>b.firstSeenAt-a.firstSeenAt||Number(b.record.id)-Number(a.record.id)).slice(0,100);
}
function readArchive(key=scope()){try{const rows=JSON.parse(localStorage.getItem(key)||'[]');return Array.isArray(rows)?rows:[]}catch{return []}}
function stamp(epoch,at,row){
 const time=Number(epoch)>=1700000000?Number(epoch)*1000:(Number(row.epoch)>=1700000000?Number(row.epoch)*1000:Number(row.receivedAt))-((Number(row.uptimeMs)-Number(at))>>>0);
 return new Date(time).toLocaleString('es-AR');
}
function describeEvent(event){
 const id=Number(event.subject),v=Number(event.value);
 switch(Number(event.kind)){
  case 1:return 'Arranque del Wemos';
  case 2:return `Relé ${id}: orden de ${v?'encendido':'apagado'}`;
  case 3:return v===3?'Wi-Fi conectado':`Cambio de Wi-Fi (estado ${v})`;
  case 4:return 'Inicio de publicación remota';
  case 5:return `Fin de publicación remota (resultado ${v})`;
  case 6:return `Sensor ${id}: comienza un fallo de lectura`;
  case 7:return `Sensor ${id}: vuelve una lectura válida`;
  case 8:return `Sensor ${id}: reinicio del lector, sin cortar alimentación`;
  case 9:return `Sensor ${id}: cambia el error de lectura`;
  case 10:return 'Inicio de envío del diagnóstico a nube';
  case 11:return `Fin de envío del diagnóstico (resultado ${v})`;
  default:return 'Evento registrado';
 }
}
function cloudContext(){
 const w=workspace(),api=globalThis.GrowSupabase?.client;
 return w?.id&&api&&!globalThis.GrowAuth?.isLocal?.()?{workspaceId:w.id,canEdit:['owner','editor'].includes(w.role),api}:null;
}
function cloudMessage(text){const node=$('sensorIncidentCloudMessage');if(node)node.textContent=text;}
async function readCloud(force=false){
 const context=cloudContext(),key=scope();if(!context){cloudMessage('El respaldo en nube requiere iniciar sesión y seleccionar un proyecto.');return;}
 if(!force&&Date.now()-cloudFetchedAt<120000)return;cloudFetchedAt=Date.now();
 const [latestResult,archiveResult]=await Promise.all([
  context.api.from('sensor_diagnostic_reports').select('observed_at,received_at,payload').eq('workspace_id',context.workspaceId).eq('device_key',GrowDevice.address()).limit(1),
  context.api.from('sensor_incident_archive').select('boot_id,incident_id,firmware,report_uptime_ms,report_epoch,first_received_at,last_received_at,record').eq('workspace_id',context.workspaceId).eq('device_key',GrowDevice.address()).order('last_received_at',{ascending:false}).limit(100)
 ]);
 if(key!==scope())return;
 if(latestResult.error||archiveResult.error)throw latestResult.error||archiveResult.error;
 let rows=readArchive(key);
 for(const item of archiveResult.data||[]){
  const report={bootId:Number(item.boot_id),firmware:item.firmware,uptimeMs:Number(item.report_uptime_ms),epoch:Number(item.report_epoch),incidents:[item.record]};
  rows=merge(rows,report,Date.parse(item.last_received_at));
 }
 localStorage.setItem(key,JSON.stringify(rows));
 const row=latestResult.data?.[0];cloudReceipt=row?.received_at||null;
 if(row&&!latest){latest=row.payload;latestScope=key;}
 cloudMessage(row?'Última recepción en nube: '+new Date(row.received_at).toLocaleString('es-AR')+'. Disponible para continuar el análisis.':'Todavía no hay una muestra recibida en nube para este controlador.');render();
}
async function saveCloud(report){
 const context=cloudContext(),key=scope();if(!context||!context.canEdit)return;
 const {error}=await context.api.rpc('save_sensor_diagnostic_report',{p_workspace_id:context.workspaceId,p_device_key:GrowDevice.address(),p_report:report,p_observed_at:new Date().toISOString()});
 if(key!==scope())return;if(error)throw error;
 cloudMessage('Respaldo en nube confirmado a las '+new Date().toLocaleTimeString('es-AR')+'.');
 const c=report.diagnosticCloud;
 if(c?.configured&&c.workspaceId!==context.workspaceId){cloudMessage('Copia guardada en este proyecto. El envío autónomo del Wemos está vinculado a otro proyecto.');return;}
 if(c&&(!c.configured||c.state==='blocked'&&[401,403].includes(Number(c.lastResult)))){
  const result=await context.api.rpc('provision_sensor_diagnostics',{p_workspace_id:context.workspaceId,p_device_key:GrowDevice.address()});
  if(key!==scope())return;if(result.error)throw result.error;
  await GrowDevice.pairSensorIncidentCloud({workspaceId:context.workspaceId,deviceKey:GrowDevice.address(),token:result.data});
  cloudMessage('Respaldo guardado. Envío autónomo vinculado; esperando su primera recepción.');
 }else if(c?.configured){
  cloudMessage('Respaldo guardado. Envío autónomo '+(c.state==='connected'?'confirmado; último envío hace '+Number(c.lastSuccessAgeSeconds)+' s.':c.state==='publishing'?'en curso.':c.state==='blocked'?'detenido (resultado '+Number(c.lastResult)+').':'pendiente ('+c.state+').'));
 }else cloudMessage('Respaldo guardado desde esta aplicación. Este firmware necesita actualizarse para enviar con la web cerrada.');
}
function render(){
 const host=$('sensorIncidentList');if(!host)return;
 const rows=readArchive(),current=latest&&latestScope===scope()?latest:null;
 host.innerHTML=rows.slice(0,20).map(row=>{
  const i=row.record,oldBoot=current&&row.bootId!==current.bootId;
  const state=i.recovered?'Lectura recuperada':oldBoot?'Episodio sin cierre: el Wemos reinició':'Sin lectura válida';
  const duration=i.recovered?Math.round(((i.recoveredAtMs-i.startedAtMs)>>>0)/1000):null;
  return `<details class="sensor-incident"><summary>Sensor ${Number(i.sensor)} · ${esc(i.pin||'entrada registrada')} · ${esc(state)} · ${esc(stamp(i.startedEpoch,i.startedAtMs,row))}</summary><p>${i.hadPriorReading?'Pérdida de una lectura que funcionaba.':'Sin lectura válida desde el arranque.'} ${duration===null?'':`Duración: ${duration} s.`} Intentos fallidos: ${Number(i.failures)||0}. Reinicios del lector: ${Number(i.readerRestarts)||0}.</p><p>Primer error: ${esc(errors[i.firstError]||i.firstError)}. Último error: ${esc(errors[i.lastError]||i.lastError)}.</p><p>Al detectar el fallo: Wi-Fi ${Number(i.wifiStatus)===3?'conectado':'sin conexión'}${Number(i.wifiStatus)===3?` (${Number(i.rssi)} dBm)`:''}; publicación remota ${i.cloudActive?'en curso':'inactiva'}; RAM libre ${Number(i.heap)||0} bytes.</p><strong>Eventos previos registrados — hasta 2 minutos antes</strong>${(i.before||[]).length?'<ul>'+i.before.map(event=>`<li>${(((i.startedAtMs-event.atMs)>>>0)/1000).toFixed(1)} s antes: ${esc(describeEvent(event))}</li>`).join('')+'</ul>':'<p>No hay eventos previos en la ventana conservada. Esto no descarta una perturbación eléctrica externa.</p>'}${i.omittedBefore?`<p>Se omitieron ${Number(i.omittedBefore)} eventos antiguos de esta ventana.</p>`:''}${i.recovered?'<p>Se detectó una lectura válida. El registro no permite saber si hubo una desconexión manual.</p>':''}</details>`;
 }).join('')||'<p class="field-help">Todavía no se registraron episodios. El Wemos comenzará a conservarlos cuando una lectura falle.</p>';
 $('downloadSensorIncidents').disabled=!current&&!rows.length;
}
async function refresh(force=false){
 const currentScope=scope();if(renderedScope!==currentScope){renderedScope=currentScope;latest=null;latestScope='';cloudFetchedAt=0;cloudReceipt=null;render();}
 if(busy)return;
 if(!globalThis.GrowDevice?.isEnabled?.()||!globalThis.GrowDevice?.getSensorIncidents){try{await readCloud(force)}catch{cloudMessage('No se pudo consultar el respaldo en nube.');}return;}
 if(!force&&Date.now()-lastPoll<30000)return;
 busy=true;lastPoll=Date.now();const key=scope();
 try{
  try{await readCloud(force)}catch{cloudMessage('No se pudo consultar la nube. La copia local sigue disponible.');}
  const data=await GrowDevice.getSensorIncidents();if(key!==scope())return;
  if(data?.schemaVersion!==1)throw new Error('unsupported');
  latest=data;latestScope=key;const rows=merge(readArchive(key),data);
  try{localStorage.setItem(key,JSON.stringify(rows))}catch{throw new Error('storage_full')}
  const message=$('sensorIncidentMessage');if(message)message.textContent=`Actualizado: ${new Date().toLocaleTimeString('es-AR')}. ${rows.length} episodios conservados en este navegador.${data.evictedIncidents?` El Wemos reemplazó ${data.evictedIncidents} episodios antiguos de su memoria limitada.`:''}`;
  render();
  try{await saveCloud(data)}catch{cloudMessage('No se confirmó el respaldo en nube. Se conserva la copia local; se reintentará con la aplicación abierta.');}
 }catch(error){if(key!==scope())return;const node=$('sensorIncidentMessage');if(node)node.textContent=error.status===404||error.message==='unsupported'?'El firmware instalado todavía no ofrece el registro de incidentes.':error.message==='storage_full'?'El navegador no pudo conservar el registro. Descargá el informe disponible.':'No se pudo actualizar el registro del Wemos. Se conserva la copia de este navegador.';render();}
 finally{busy=false;}
}
function download(){
 const report={schemaVersion:1,lastCloudReceipt:cloudReceipt,exportedAt:new Date().toISOString(),controller:GrowDevice.address(),latest:latestScope===scope()?latest:null,archive:readArchive()};
 const url=URL.createObjectURL(new Blob([JSON.stringify(report,null,2)],{type:'application/json'})),link=document.createElement('a');link.href=url;link.download='growmanager-incidentes-sensores.json';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);
}
document.addEventListener('click',event=>{if(event.target.closest('#refreshSensorIncidents'))refresh(true);if(event.target.closest('#downloadSensorIncidents'))download();});
setInterval(()=>{if(!document.hidden)refresh()},30000);
globalThis.SensorDiagnostics=Object.freeze({refresh,merge,describeEvent,readCloud,saveCloud});
})();
