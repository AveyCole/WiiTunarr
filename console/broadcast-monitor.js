/* Read the committed PC output. Private previews never start the on-air timer. */
const durationPayload=payload;
payload=function(){return {...durationPayload(),durationSeconds:Number($('broadcastDuration').value)}};
const durationDraft=draft;
draft=function(){durationDraft();let d=JSON.parse(localStorage.getItem('draft')||'{}');d.durationSeconds=Number($('broadcastDuration').value);localStorage.setItem('draft',JSON.stringify(d))};
try{let d=JSON.parse(localStorage.getItem('draft')||'{}');if([...$('broadcastDuration').options].some(o=>o.value===String(d.durationSeconds)))$('broadcastDuration').value=d.durationSeconds}catch{}
const durationPreset=usePreset;
usePreset=function(){durationPreset();let p=presets[$('presetList').value];$('broadcastDuration').value=p?.durationSeconds??30};
const durationConfirm=confirmBroadcast;
confirmBroadcast=function(){if(Number($('broadcastDuration').value)&&!capabilities.timedBroadcast){notice('Run the updated desktop updater to enable timed broadcasts.');return}durationConfirm()};
const durationBroadcast=broadcast;
broadcast=async function(){if(Number($('broadcastDuration').value)&&!capabilities.timedBroadcast){notice('The PC needs the timed-broadcast update.');return}await durationBroadcast();await monitorBroadcast()};
let monitorBusy=false,monitorFrameUrl=null;
async function monitorBroadcast(){
 if(monitorBusy||document.hidden)return;monitorBusy=true;
 try{
  const state=await(await api('/api/announcement/status')).json();capabilities=state.capabilities||{};
  $('monitorState').textContent=state.active?'ON AIR':'REGULAR PROGRAMMING';
  if(!state.active){$('onAirFrame').style.display='none';$('broadcastCountdown').textContent=state.lastBroadcast?.reason==='elapsed'?'Timed broadcast ended. Programming restored.':'No broadcast active.';return}
  $('broadcastCountdown').textContent=state.remainingSeconds!=null?Math.ceil(state.remainingSeconds)+' seconds remaining on PC':'On air until restored manually';
  const r=await api('/api/announcement/image');if(r.status===204){$('onAirFrame').style.display='none';return}
  let next=URL.createObjectURL(await r.blob());$('onAirFrame').src=next;$('onAirFrame').style.display='block';if(monitorFrameUrl)URL.revokeObjectURL(monitorFrameUrl);monitorFrameUrl=next;
 }catch(e){$('monitorState').textContent='MONITOR OFFLINE';$('broadcastCountdown').textContent='Cannot verify output: '+e.message;$('onAirFrame').style.display='none'}finally{monitorBusy=false}
}
setInterval(monitorBroadcast,250);monitorBroadcast();
