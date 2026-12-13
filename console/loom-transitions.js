const transitionStyles=['Iris rings','Venetian blinds','Pixel dissolve','Clock sweep','Film splice','Folded tiles','Zipper','Wave curtain','Spiral shutters'];
function drawTransition(ctx,style,img,alpha,layer,t,warp){
 if(!transitionStyles.includes(style)&&style!=='Clean cut')return false;
 const w=ctx.canvas.width,h=ctx.canvas.height,iw=img.naturalWidth||img.width,ih=img.naturalHeight||img.height;
 const scale=Math.max(w/iw,h/ih),dw=iw*scale,dh=ih*scale,x=(w-dw)/2,y=(h-dh)/2;
 const draw=()=>ctx.drawImage(img,x,y,dw,dh);
 ctx.save();ctx.globalCompositeOperation='source-over';ctx.globalAlpha=1;
 if(!layer||alpha>=1){draw();ctx.restore();return true;}
 if(style==='Clean cut'){if(alpha>=.5)draw();ctx.restore();return true;}
 if(alpha<=0){ctx.restore();return true;}
 const r=Math.hypot(w,h)/2,p=alpha,turn=Math.PI*2;
 ctx.beginPath();
 if(style==='Iris rings'){
   for(let i=0;i<7;i++){const outer=r*(i+p)/7,inner=r*i/7;
     ctx.moveTo(w/2+outer,h/2);ctx.arc(w/2,h/2,outer,0,turn);if(inner){ctx.moveTo(w/2+inner,h/2);ctx.arc(w/2,h/2,inner,0,turn,true);}}
 }else if(style==='Clock sweep'||style==='Spiral shutters'){
   const count=style==='Clock sweep'?1:10;
   for(let i=0;i<count;i++){const angle=i*turn/count+t*.12*warp;ctx.moveTo(w/2,h/2);ctx.arc(w/2,h/2,r+1,angle,angle+p*turn/count);ctx.closePath();}
 }else if(style==='Film splice'){
   ctx.rect(0,0,w,h*p);ctx.clip();ctx.translate(0,-h*(1-p));draw();ctx.restore();return true;
 }else if(style==='Wave curtain'){
   ctx.moveTo(0,0);for(let i=0;i<=32;i++){const yy=i*h/32;ctx.lineTo(p*w+Math.sin(i*.31+t)*Math.sin(Math.PI*p)*w*.2*warp,yy);}ctx.lineTo(0,h);ctx.closePath();
 }else if(style==='Pixel dissolve'||style==='Folded tiles'){
   const n=12,m=Math.max(4,Math.round(n*h/w));
   for(let j=0;j<m;j++)for(let i=0;i<n;i++){
     const hash=Math.abs(Math.sin(i*127.1+j*311.7+1)*43758.5453)%1;
     if(style==='Pixel dissolve'){if(hash<p)ctx.rect(i*w/n,j*h/m,w/n+1,h/m+1);}
     else{const q=Math.max(0,Math.min(1,2*p-hash));ctx.rect((i+(1-q)/2)*w/n,j*h/m,q*w/n,h/m+1);}
   }
 }else for(let i=0;i<14;i++){
   if(style==='Zipper')ctx.rect(i%2?(1-p)*w:0,i*h/14,p*w,h/14+1);
   else ctx.rect(0,i*h/14,w,p*h/14);
 }
 ctx.clip();draw();ctx.restore();return true;
}

