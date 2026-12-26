// Per-component surface settings. The glass controls follow LumeStudioSettings
// in material_api.h; Acrylic defaults follow acrylic_background.h.

// The components with their own set (glass_scope.h); a page exists for some.
export const glassComponents=['dock','dynamicIsland','calendar','notes','organizer','radial','music','weather','almanac','performance','todayTodo','clock','pomodoro','countdown','moments','deviceBattery','courseSchedule'];

// key: [min, max, step, default]
export const glassRanges={
  refThickness:[1,80,0.01,20],refFactor:[1,4,0.01,1.4],refDistance:[0,0.2,0.001,0.05],refDispersion:[0,50,0.01,7],
  tintRed:[0,255,1,255],tintGreen:[0,255,1,255],tintBlue:[0,255,1,255],tintAlpha:[0,1,0.01,0],
  blurRadius:[1,200,1,1],
  glareAngle:[-180,180,0.01,0],glareFactor:[0,120,0.01,90],glareRange:[0,100,0.01,30],glareHardness:[0,100,0.01,20],
  glareConvergence:[0,100,0.01,50],glareOppositeFactor:[0,100,0.01,80],
  fresnelFactor:[0,100,0.01,20],fresnelRange:[0,100,0.01,30],fresnelHardness:[0,100,0.01,20],
  darkEdgeFactor:[0,100,1,30],darkEdgeWidth:[0,10,0.1,1],darkEdgeRange:[0,100,1,75],darkEdgeFade:[0,100,1,67],
  darkEdgeSoftness:[0,5,0.1,0],darkEdgeLighting:[0,100,1,25],
  shadowFactor:[0,100,0.01,15],shadowExpand:[2,100,0.01,25],shadowX:[-20,20,0.1,0],shadowY:[-20,20,0.1,-10],
  // 磨砂玻璃 reads only these three.
  frostTint:[0,100,1,70],frostBlur:[0,100,1,60],frostBrightness:[0,100,1,50],
  acrylicOpacity:[0,100,1,66],acrylicBlur:[0,100,1,60],acrylicGrain:[0,100,1,12],
  // The widget's corner radius (DIP); no glass value, it shapes any material.
  cornerRadius:[0,48,1,22],
};
// The desktop widgets whose corner radius can be set.
export const cornerComponents=['dock','calendar','weather','almanac','performance','todayTodo','clock','pomodoro','countdown','moments','deviceBattery','courseSchedule'];
export const acrylicKeys=['acrylicColor','acrylicOpacity','acrylicBlur','acrylicGrain'];
// Desktop widgets (not Dock / island): the scopes the one-click preset
// can be applied to in one go.
export const widgetGlassComponents=['calendar','notes','organizer','music','weather','almanac','performance','todayTodo','clock','pomodoro','countdown','moments','deviceBattery','courseSchedule'];
// Recommended liquid glass for desktop widgets: readability first —
// stronger blur and a slightly deeper white tint than the Dock preset so
// text stays legible over busy wallpaper, calmer refraction/dispersion,
// soft top glare and fresnel rim, gentle shadow.
export const liquidGlassRecommended=()=>({
  cornerRadius:24,refThickness:22,refFactor:1.5,refDistance:0.05,refDispersion:6,
  tintRed:255,tintGreen:255,tintBlue:255,tintAlpha:0.12,blurRadius:36,blurEdge:true,
  glareFactor:60,glareRange:34,glareHardness:24,glareConvergence:50,glareOppositeFactor:40,
  fresnelFactor:28,fresnelRange:34,fresnelHardness:24,
  darkEdgeFactor:24,darkEdgeWidth:1.2,shadowFactor:20,shadowExpand:36,shadowX:0,shadowY:-8,
});
export const glassDefaults=()=>({...Object.fromEntries(Object.entries(glassRanges).map(([key,range])=>[key,range[3]])),blurEdge:true,acrylicColor:0x203942});

const exact=(value,keys)=>!!value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).length===keys.length&&keys.every(key=>Object.hasOwn(value,key));
export const validGlassValue=(key,value)=>key==='blurEdge'?typeof value==='boolean':
  key==='acrylicColor'?Number.isInteger(value)&&value>=0&&value<=0xffffff:
  Object.hasOwn(glassRanges,key)&&typeof value==='number'&&Number.isFinite(value)&&value>=glassRanges[key][0]&&value<=glassRanges[key][1]&&
    (!acrylicKeys.includes(key)||Number.isInteger(value));
// A value put on its control's step and inside its range.
export function glassValue(key,value) {
  const [min,max,step]=glassRanges[key],decimals=step>=1?0:step>=0.1?1:step>=0.01?2:3;
  return Number(Math.min(max,Math.max(min,value)).toFixed(decimals));
}
export const glassDecimals=key=>{const step=glassRanges[key][2];return step>=1?0:step>=0.1?1:step>=0.01?2:3;};
export function validGlassSettingsCommand(action,fields={}) {
  if(action==='snapshot')return exact(fields,[]);
  if(action==='reset')return glassComponents.includes(fields?.component)&&(exact(fields,['component'])||
    (exact(fields,['component','target'])&&['glass','acrylic'].includes(fields.target)));
  return action==='set'&&exact(fields,['component','key','value','final'])&&glassComponents.includes(fields.component)&&
    validGlassValue(fields.key,fields.value)&&typeof fields.final==='boolean';
}
export function validGlassSettingsState(message) {
  const keys=Object.keys(glassDefaults());
  return exact(message,['version','type','components','saved'])&&message.version===1&&message.type==='glass-settings-state'&&
    typeof message.saved==='boolean'&&exact(message.components,glassComponents)&&
    glassComponents.every(component=>exact(message.components[component],keys)&&
      keys.every(key=>validGlassValue(key,message.components[component][key])));
}
