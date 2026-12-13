/* Temporal Loom engine from the user's KinoCut source. Still-frame image output. */
editor.fx={...loomDefaults};editor.fxTime=2;
const originalRenderEditor=renderEditor;
renderEditor=function(ctx,selection){originalRenderEditor(ctx,selection);if(hasLoomFx(editor.fx)){let processor=createLoomProcessor(ctx);processor.draw(editor.fx,'broadcast-image',editor.fxTime,false,null,1)}};
const syncLoomInputs=installLoomControls($('loomControls'),(key,value)=>{rememberEditor();editor.fx={...editor.fx,[key]:value};drawEditor()});
window.syncConsoleFx=function(){syncLoomInputs(editor.fx);$('animateLoom').checked=!!editor.animate;$('loomDuration').value=editor.loopSeconds||6;$('loomSpeed').value=editor.loopSpeed||1;$('loomTime').value=editor.fxTime;$('loomTimeLabel').textContent=editor.fxTime+' s'};
function setLoomTime(value){rememberEditor();editor.fxTime=Number(value);$('loomTimeLabel').textContent=value+' s';drawEditor()}
function resetConsoleFx(){rememberEditor();editor.fx={...loomDefaults};editor.fxTime=2;syncConsoleFx();drawEditor()}
syncConsoleFx();

let animationData=null,previewAnimationTimer=null,animationSource=null;
const stillPayload=payload;
payload=function(){let p=stillPayload();if(animationData&&p.mode==='image'){if(!capabilities.animatedBroadcast)throw Error('The PC bridge needs the animation update.');p.animation=animationData}return p};
const oldChooseImage=chooseImage;
chooseImage=async function(input){animationData=null;return oldChooseImage(input)};
const oldBrowserImage=receiveBrowserImage;
receiveBrowserImage=function(data,name){animationData=null;return oldBrowserImage(data,name)};
const oldUsePreset=usePreset;
usePreset=function(){animationData=null;let p=presets[$('presetList').value];oldUsePreset();animationData=p?.animation||null};
const oldPreview=preview;
preview=async function(){
 clearInterval(previewAnimationTimer);
 if(editor.animate&&$('mode').value==='image'&&(!animationData||animationSource!==JSON.stringify(editorState()))&& !busy)await applyEditor();
 await oldPreview();
 if(animationData&&$('mode').value==='image'){
  const frames=await Promise.all(animationData.frames.map(frame=>new Promise((resolve,reject)=>{let img=new Image();img.onload=()=>resolve(img);img.onerror=()=>reject(Error('Animation frame failed to load'));img.src='data:image/jpeg;base64,'+frame})));
  let i=0;const began=performance.now();$('preview').src=frames[0].src;
  previewAnimationTimer=setInterval(()=>{i=Math.floor((performance.now()-began)*animationData.fps/1000)%frames.length;$('preview').src=frames[i].src},1000/animationData.fps);
  if(new Set(animationData.frames).size<2)notice('Preview is static: these FX do not change over time. Try a moving FX preset or increase organic warp strength.');
 }
};
function motionStarter(){rememberEditor();editor.fx={...loomDefaults,psy:'Palette cycling',spatial:'Chromatic shadow',spaceMix:35};editor.animate=true;syncConsoleFx();drawEditor();$('animationWarning').textContent='Moving palette and chromatic shadow enabled. Preview animated broadcast to watch it.'}
async function previewEditorAnimation(){await applyEditor();if(animationData)await preview()}

applyEditor=async function(){if(busy)return;busy=true;let button=document.querySelector('button[onclick="applyEditor()"]');button.disabled=true;try{
 animationData=null;await Promise.all(editor.layers.map(l=>loadEditorFont(l.font)));pictureData=await exportEdited();
 if(editor.animate){
  const fps=10,seconds=editor.loopSeconds||6,speed=editor.loopSpeed||1,frames=[],canvas=document.createElement('canvas'),small=document.createElement('canvas');
  canvas.width=editor.width;canvas.height=editor.height;small.width=448;small.height=336;
  const ctx=canvas.getContext('2d'),smallCtx=small.getContext('2d'),processor=createLoomProcessor(ctx),fx={...editor.fx};
  for(let i=0;i<seconds*fps;i++){originalRenderEditor(ctx,false);processor.draw(fx,'broadcast-loop',editor.fxTime+i/fps*speed,false,null,i);smallCtx.drawImage(canvas,0,0,448,336);frames.push(small.toDataURL('image/jpeg',.86).split(',')[1]);if(i%3===0){notice('Preparing animation '+Math.round(100*i/(seconds*fps))+'%');await new Promise(resolve=>setTimeout(resolve,0))}}
  if(frames.reduce((n,f)=>n+f.length,0)>18*1024*1024)throw Error('Animation is too large. Choose a shorter loop.');
  animationData={frames,fps};
  $('animationWarning').textContent=new Set(frames).size<2?'This combination is static. RGB misregistration and zero-strength warps will not move. Try a moving FX preset.':'';
 }
 animationSource=JSON.stringify(editorState());$('mode').value='image';$('fit').value='Fit';layout();draft();document.querySelector('nav button[onclick*=studio]').click();notice(animationData?'Animated loop ready. Visual preview plays it privately; Broadcast sends it to the PC.':'Still image ready. Preview before broadcasting.');
}catch(e){animationData=null;notice('Cannot prepare broadcast: '+e.message)}finally{busy=false;button.disabled=false}};
