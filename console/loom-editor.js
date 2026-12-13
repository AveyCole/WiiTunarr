"use strict";

// The rack and morph implementations come from Temporal Loom. Clip times drive them here.
const clipResolution = true;
const loomDefaults = {
  psy:"Clean", color:70, bands:7, trail:0, feedback:"Flow",
  era:"Clean", damage:65, pitch:4,
  layout:"Off", size:23, count:20, opacity:85, grainRate:1, drift:50,
  spatial:"Off", spaceMix:70, spaceScale:55, fxRate:1,
  organic:"Off", strength:.65, transition:"Off", transitionLength:.6, seed:1,
  printMode:"Off", printDetail:640, printContrast:130, printMix:100,
  printInk:"#244959", printPaper:"#d6ad7c"
  , exposure:0, contrast:0, saturation:100, temperature:0
};
const loomGroups = [
  ["Basic Color", [["exposure","Exposure",-3,3,.05," EV"],["contrast","Contrast",-100,100,1],
    ["saturation","Saturation",0,200,1,"%"],["temperature","Temperature",-100,100,1]]],
  ["Color", [["psy","Treatment",rackOptions.psy],["color","Depth",0,100,1,"%"],["bands","Bands",2,20,1]]],
  ["Duotone Print", [["printMode","Treatment",["Off","Dithered Ink"]],["printDetail","Detail",160,960,20],
    ["printContrast","Contrast",60,200,5,"%"],["printMix","Mix",0,100,1,"%"],
    ["printInk","Ink","color"],["printPaper","Paper","color"]]],
  ["Signal", [["era","Treatment",rackOptions.era],["damage","Damage",0,100,1,"%"],["pitch","Pixel size",1,16,1," px"]]],
  ["Grains", [["layout","Arrangement",rackOptions.layout],["size","Size",2,80,1,"%"],["count","Count",1,64,1],["opacity","Mix",0,100,1,"%"],["grainRate","Rearrangements",0,12,.25," Hz"],["drift","Drift",0,100,1,"%"]]],
  ["Space and feedback", [["spatial","Frame effect",rackOptions.spatial],["spaceMix","Mix",0,100,1,"%"],["spaceScale","Scale",0,100,1,"%"],["trail","Feedback trail",0,90,1,"%"],["feedback","Trail shape",rackOptions.feedback]]],
  ["Motion and transition", [["organic","Organic morph",["Off",...organicStyles]],["strength","Warp",0,1,.01],["fxRate","Motion",0,4,.05,"×"],["transition","Entrance",["Off",...transitionStyles]],["transitionLength","Duration",.1,3,.05," s"]]]
];
function hasLoomFx(s) {
  return Boolean(s && (s.psy !== "Clean" || s.era !== "Clean" || s.layout !== "Off" ||
    s.spatial !== "Off" || s.organic !== "Off" || s.transition !== "Off" || s.trail > 0 ||
    hasDitheredInk(s) || hasBasicColor(s)));
}

function hasBasicColor(s) {
  return s.exposure || s.contrast || s.temperature || (s.saturation ?? 100) !== 100 || s.cube;
}

function parseCube(source) {
  let size = 0;
  const values = [];
  let domainMin = [0,0,0], domainMax = [1,1,1];
  for (const line of source.split(/\r?\n/)) {
    const fields = line.split("#",1)[0].trim().split(/\s+/);
    if (!fields[0] || fields[0] === "TITLE") continue;
    if (fields[0] === "LUT_3D_SIZE") { size = Number(fields[1]); continue; }
    if (fields[0] === "DOMAIN_MIN" || fields[0] === "DOMAIN_MAX") {
      const bounds = fields.slice(1).map(Number);
      if (bounds.length !== 3 || bounds.some(v => !Number.isFinite(v))) throw Error("Invalid LUT domain.");
      if (fields[0] === "DOMAIN_MIN") domainMin = bounds;
      else domainMax = bounds;
      continue;
    }
    const rgb = fields.map(Number);
    if (rgb.length !== 3 || rgb.some(v => !Number.isFinite(v))) throw Error("Choose a 3D .cube LUT.");
    values.push(...rgb);
  }
  if (!Number.isInteger(size) || size < 2 || size > 65 || values.length !== size**3*3 ||
      domainMax.some((v,i) => v <= domainMin[i])) throw Error("Invalid or unsupported 3D .cube LUT.");
  return {size,domainMin,domainMax,values:Float32Array.from(values)};
}

function drawBasicColor(ctx, settings, buffer, pixels, lut) {
  const {width,height} = ctx.canvas;
  if (buffer.width !== width || buffer.height !== height) {
    buffer.width = width;
    buffer.height = height;
  }
  pixels.clearRect(0,0,width,height);
  pixels.drawImage(ctx.canvas,0,0);
  const frame = pixels.getImageData(0,0,width,height), data = frame.data;
  const exposure = 2 ** (settings.exposure || 0);
  const contrast = 1 + (settings.contrast || 0) / 100;
  const saturation = (settings.saturation ?? 100) / 100;
  const warmth = (settings.temperature || 0) * .55;
  const coordinate = (value,channel) => Math.max(0,Math.min(lut.size-1,
    (value/255-lut.domainMin[channel])/(lut.domainMax[channel]-lut.domainMin[channel])*(lut.size-1)));
  for (let i=0;i<data.length;i+=4) {
    if (!data[i+3]) continue;
    const r = (data[i]*exposure-127.5)*contrast+127.5+warmth;
    const g = (data[i+1]*exposure-127.5)*contrast+127.5;
    const b = (data[i+2]*exposure-127.5)*contrast+127.5-warmth;
    const y = .2126*r+.7152*g+.0722*b;
    let red = y+(r-y)*saturation, green = y+(g-y)*saturation, blue = y+(b-y)*saturation;
    if (lut) {
      const x = coordinate(red,0), y = coordinate(green,1), z = coordinate(blue,2), n = lut.size;
      const loX = Math.min(n-2,Math.floor(x)), loY = Math.min(n-2,Math.floor(y)), loZ = Math.min(n-2,Math.floor(z));
      const dx=x-loX, dy=y-loY, dz=z-loZ;
      const at=(loX+n*(loY+n*loZ))*3, row=n*3, plane=n*row;
      const sample = channel => {
        const v=lut.values, a=at+channel;
        const low=(v[a]+(v[a+3]-v[a])*dx)*(1-dy)+(v[a+row]+(v[a+row+3]-v[a+row])*dx)*dy;
        const hi=a+plane;
        const high=(v[hi]+(v[hi+3]-v[hi])*dx)*(1-dy)+(v[hi+row]+(v[hi+row+3]-v[hi+row])*dx)*dy;
        return (low+(high-low)*dz)*255;
      };
      red=sample(0); green=sample(1); blue=sample(2);
    }
    data[i]=red; data[i+1]=green; data[i+2]=blue;
  }
  ctx.putImageData(frame,0,0);
}

function hasDitheredInk(settings) {
  return settings.printMode === "Dithered Ink" && (settings.printMix ?? loomDefaults.printMix) > 0;
}

function printColor(value, fallback) {
  const hex = parseInt(/^#[0-9a-f]{6}$/i.test(value) ? value.slice(1) : fallback.slice(1), 16);
  return [hex >> 16, (hex >> 8) & 255, hex & 255];
}

function ditherInk(pixels, width, height, ink, paper, contrast) {
  // Serpentine error diffusion leaves a mix of isolated dots and short connected marks.
  let row = new Float32Array(width + 2);
  let next = new Float32Array(width + 2);
  for (let y = 0; y < height; y++) {
    const direction = y % 2 ? -1 : 1;
    for (let x = direction > 0 ? 0 : width - 1; x >= 0 && x < width; x += direction) {
      const index = (y * width + x) * 4;
      const cell = x + 1;
      const luma = (pixels[index] * .2126 + pixels[index + 1] * .7152 + pixels[index + 2] * .0722) / 255;
      const value = Math.max(0, Math.min(1, (luma - .5) * contrast + .5)) + row[cell];
      // A fixed, slight threshold variation breaks up grids without adding time-dependent noise.
      const hash = Math.imul(x + 1, 0x45d9f3b) ^ Math.imul(y + 1, 0x27d4eb2d);
      const threshold = .5 + (((hash ^ (hash >>> 12)) & 255) / 255 - .5) * .085;
      const usePaper = value >= threshold;
      const error = (value - Number(usePaper)) / 16;
      row[cell + direction] += error * 7;
      next[cell - direction] += error * 3;
      next[cell] += error * 5;
      next[cell + direction] += error;
      const color = usePaper ? paper : ink;
      pixels[index] = color[0];
      pixels[index + 1] = color[1];
      pixels[index + 2] = color[2];
    }
    [row, next] = [next, row];
    next.fill(0);
  }
}

function drawDitheredInk(ctx, settings, buffer, pixels) {
  const {width, height} = ctx.canvas;
  const detail = Math.max(160, Math.min(960, Number(settings.printDetail) || loomDefaults.printDetail));
  const scale = Math.min(1, detail / Math.max(width, height));
  const w = Math.max(1, Math.round(width * scale));
  const h = Math.max(1, Math.round(height * scale));
  if (buffer.width !== w || buffer.height !== h) {
    buffer.width = w;
    buffer.height = h;
  }
  pixels.clearRect(0, 0, w, h);
  pixels.drawImage(ctx.canvas, 0, 0, w, h);
  const frame = pixels.getImageData(0, 0, w, h);
  const ink = printColor(settings.printInk, loomDefaults.printInk);
  const paper = printColor(settings.printPaper, loomDefaults.printPaper);
  const contrast = Math.max(.6, Math.min(2, (Number(settings.printContrast) || loomDefaults.printContrast) / 100));
  ditherInk(frame.data, w, h, ink, paper, contrast);
  pixels.putImageData(frame, 0, 0);
  const mix = Math.min(1, (settings.printMix ?? loomDefaults.printMix) / 100);
  ctx.save();
  ctx.imageSmoothingEnabled = false;
  ctx.globalAlpha = mix;
  if (mix === 1) ctx.clearRect(0, 0, width, height);
  ctx.drawImage(buffer, 0, 0, width, height);
  ctx.restore();
}

function createLoomProcessor(ctx, textLayer = false, livePreview = false) {
  const rack = installRack(document.createElement("div"));
  const image = document.createElement("canvas");
  const previous = document.createElement("canvas");
  const output = document.createElement("canvas");
  const out = output.getContext("2d", {willReadFrequently:true});
  const printBuffer = document.createElement("canvas");
  const printPixels = printBuffer.getContext("2d", {willReadFrequently:true});
  let organic, state, key, lastTime = null, lastStrength, lastSourceVersion, hadPrevious = false;
  let lutSource, lut;
  const copy = (canvas, source, scale = 1) => {
    const width = Math.max(1,Math.round(source.width*scale)), height = Math.max(1,Math.round(source.height*scale));
    if (canvas.width !== width || canvas.height !== height) {
      canvas.width = width;
      canvas.height = height;
    }
    const drawing = canvas.getContext("2d");
    drawing.clearRect(0,0,width,height);
    drawing.drawImage(source,0,0,width,height);
  };

  function reset() {
    key = null;
    lastTime = null;
    hadPrevious = false;
  }
  function draw(settings, clipKey, localTime, rememberPrevious = false, strengthOverride = null, sourceVersion = null) {
    if (key !== clipKey || state !== settings || (lastTime !== null && localTime < lastTime - .001)) {
      if (key !== clipKey) {
        hadPrevious = rememberPrevious && key !== null;
        if (hadPrevious) copy(previous, image);
      }
      rack.restore(settings);
      // Keep the rack's stateful grain and trail logic while aligning its oscillator with clip time.
      rack.advance(localTime);
      key = clipKey;
      state = settings;
      lastTime = null;
    }
    if (Math.abs(localTime - (lastTime ?? Infinity)) < .0001 && strengthOverride === lastStrength && sourceVersion === lastSourceVersion) {
      if (hasLoomFx(settings)) {
        if (textLayer) ctx.clearRect(0,0,ctx.canvas.width,ctx.canvas.height);
        ctx.drawImage(output,0,0,ctx.canvas.width,ctx.canvas.height);
      }
      return;
    }
    const scale = livePreview ? Math.min(1,900/Math.max(ctx.canvas.width,ctx.canvas.height)) : 1;
    copy(image,ctx.canvas,scale);
    const delta = lastTime === null ? 1 / 30 : Math.min(.15, localTime - lastTime);
    const clock = lastTime === null ? localTime * (settings?.fxRate ?? 1) : rack.advance(delta);
    lastTime = localTime;
    lastStrength = strengthOverride;
    lastSourceVersion = sourceVersion;
    if (!hasLoomFx(settings)) return;
    if (output.width !== image.width || output.height !== image.height) {
      output.width = image.width;
      output.height = image.height;
    }
    const motion = {speed:1,level:0,pulse:0};
    if (textLayer) out.clearRect(0,0,image.width,image.height);
    out.drawImage(image,0,0);
    const strength = strengthOverride ?? settings.strength;
    if (settings.organic !== "Off" && strength > 0) {
      if (!organic) {
        try { organic = createOrganicRenderer(out); } catch (error) { console.warn(error); }
        organic ??= createOrganicFallback(out);
      }
      if (!organic.draw(organicStyles.indexOf(settings.organic),image,image,.45,clock,motion,settings.seed,strength)) {
        organic = createOrganicFallback(out);
        organic.draw(organicStyles.indexOf(settings.organic),image,image,.45,clock,motion,settings.seed,strength);
      }
    }
    rack.process(out,[image],delta,motion);
    if (hasBasicColor(settings)) {
      if (lutSource !== settings.cube) {
        lutSource = settings.cube;
        try { lut = lutSource ? parseCube(lutSource) : null; } catch { lut = null; }
      }
      drawBasicColor(out,settings,printBuffer,printPixels,lut);
    }
    if (hasDitheredInk(settings)) drawDitheredInk(out, settings, printBuffer, printPixels);
    if (textLayer) {
      out.save();
      out.globalCompositeOperation = "destination-in";
      out.drawImage(image,0,0);
      out.restore();
      ctx.clearRect(0,0,ctx.canvas.width,ctx.canvas.height);
    }
    if (settings.transition !== "Off" && localTime < settings.transitionLength) {
      ctx.fillStyle = "#000";
      ctx.fillRect(0,0,ctx.canvas.width,ctx.canvas.height);
      if (hadPrevious) ctx.drawImage(previous,0,0,ctx.canvas.width,ctx.canvas.height);
      drawTransition(ctx,settings.transition,output,localTime / settings.transitionLength,1,clock,settings.strength);
      // Cache the composited result when the preview requests the same frame.
      out.drawImage(ctx.canvas,0,0,output.width,output.height);
    }
    ctx.drawImage(output,0,0,ctx.canvas.width,ctx.canvas.height);
  }
  return {draw,reset};
}

function installLoomControls(host, update, textLayer = false) {
  const controls = new Map();
  for (const [title, options] of loomGroups) {
    const group = document.createElement("details");
    const summary = document.createElement("summary");
    summary.textContent = title;
    group.append(summary);
    for (const [key, name, min, max, step, unit = ""] of options) {
      if (textLayer && (key === "transition" || key === "transitionLength")) continue;
      const label = document.createElement("label");
      label.append(name);
      let input, output;
      if (Array.isArray(min)) {
        input = document.createElement("select");
        min.forEach(value => input.add(new Option(value,value)));
      } else if (min === "color") {
        input = document.createElement("input");
        input.type = "color";
      } else {
        input = document.createElement("input");
        Object.assign(input,{type:"range",min,max,step});
        output = document.createElement("output");
        label.append(output);
      }
      input.dataset.loom = key;
      label.append(input);
      input.addEventListener(output ? "input" : "change", () => {
        const value = output ? input.valueAsNumber : input.value;
        if (output) output.value = value + unit;
        update(key,value,input);
      });
      group.append(label);
      controls.set(key,{input,output,unit});
    }
    host.append(group);
  }
  return settings => {
    for (const [key, {input,output,unit}] of controls) {
      input.value = settings?.[key] ?? loomDefaults[key];
      if (output) output.value = input.value + unit;
    }
  };
}

