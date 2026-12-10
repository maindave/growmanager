(()=>{'use strict';
const $=id=>document.getElementById(id),esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const errors={none:'Sin error',not_started:'Lector sin iniciar',line_held_low:'DATA permanece en nivel bajo',response_low_timeout:'Tiempo agotado en la respuesta inicial',response_high_timeout:'Tiempo agotado esperando la respuesta del sensor',data_timeout:'Trama de datos incompleta',checksum:'Error de comprobación de datos',out_of_range:'Lectura fuera del rango válido',not_initialized:'Lector no disponible'};
let latest=null,busy=false,lastPoll=0,latestScope='',renderedScope='';
const scope=()=>`growmanager.sensor-incidents.${globalThis.GrowAuth?.getUser?.()?.id||'local'}.${globalThis.GrowDevice?.address?.()||''}`;
function merge(prior,report,receivedAt=Date.now()){
 const rows=new Map((Array.isArray(prior)?prior:[]).filter(row=>row?.record&&row.key).map(row=>[row.key,row]));
 for(const record of report.incidents||[]){
  const key=String(report.bootId)+':'+String(record.id),old=rows.get(key);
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
  default:return 'Evento registrado';
 }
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
 const currentScope=scope();if(renderedScope!==currentScope){renderedScope=currentScope;latest=null;latestScope='';render();}
 if(busy||!globalThis.GrowDevice?.isEnabled?.()||!globalThis.GrowDevice?.getSensorIncidents)return;
 if(!force&&Date.now()-lastPoll<30000)return;
 busy=true;lastPoll=Date.now();const key=scope();
 try{
  const data=await GrowDevice.getSensorIncidents();if(key!==scope())return;
  if(data?.schemaVersion!==1)throw new Error('unsupported');
  latest=data;latestScope=key;const rows=merge(readArchive(key),data);
  try{localStorage.setItem(key,JSON.stringify(rows))}catch{throw new Error('storage_full')}
  const message=$('sensorIncidentMessage');if(message)message.textContent=`Actualizado: ${new Date().toLocaleTimeString('es-AR')}. ${rows.length} episodios conservados en este navegador.${data.evictedIncidents?` El Wemos reemplazó ${data.evictedIncidents} episodios antiguos de su memoria limitada.`:''}`;
  render();
 }catch(error){if(key!==scope())return;const node=$('sensorIncidentMessage');if(node)node.textContent=error.status===404||error.message==='unsupported'?'El firmware instalado todavía no ofrece el registro de incidentes.':error.message==='storage_full'?'El navegador no pudo conservar el registro. Descargá el informe disponible.':'No se pudo actualizar el registro del Wemos. Se conserva la copia de este navegador.';render();}
 finally{busy=false;}
}
function download(){
 const report={schemaVersion:1,exportedAt:new Date().toISOString(),controller:GrowDevice.address(),latest:latestScope===scope()?latest:null,archive:readArchive()};
 const url=URL.createObjectURL(new Blob([JSON.stringify(report,null,2)],{type:'application/json'})),link=document.createElement('a');link.href=url;link.download='growmanager-incidentes-sensores.json';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);
}
document.addEventListener('click',event=>{if(event.target.closest('#refreshSensorIncidents'))refresh(true);if(event.target.closest('#downloadSensorIncidents'))download();});
setInterval(()=>{if(!document.hidden)refresh()},30000);
globalThis.SensorDiagnostics=Object.freeze({refresh,merge,describeEvent});
})();
