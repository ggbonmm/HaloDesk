export const defaultIslandNotificationPreferences=()=>({
  waterEnabled:false,waterIntervalMinutes:60,waterGoal:8,
  standEnabled:false,standIntervalMinutes:60,sleepEnabled:false,sleepTime:'23:30',sleepLeadMinutes:30,
  offWorkEnabled:false,offWorkTime:'18:00',offWorkStyle:'default',
  weatherSevere:false,weatherRain:false,weatherTemperatureDrop:false,temperatureDropDegrees:5,
  messagesQQ:false,messagesWeChat:false,messagesWeChatUia:true,messagesSystem:true,messagePreview:false,messageCooldownSeconds:30,
  updateEnabled:true,
  batteryLowEnabled:true,batteryLowThreshold:20,batteryTieredAlerts:true,batteryFullEnabled:true,batteryConnectEnabled:true,
  dndManual:false,dndScheduleEnabled:false,dndAllowQQ:false,dndAllowWeChat:false,dndSchedules:[],
});
const defaults=defaultIslandNotificationPreferences();
const ranges={waterIntervalMinutes:[15,240],waterGoal:[1,20],standIntervalMinutes:[15,240],sleepLeadMinutes:[0,120],temperatureDropDegrees:[1,15],messageCooldownSeconds:[1,45],batteryLowThreshold:[5,40]};
const exact=(value,keys)=>!!value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).length===keys.length&&keys.every(key=>Object.hasOwn(value,key));
const timePattern=/^(?:[01]\d|2[0-3]):[0-5]\d$/;
// Weekly do-not-disturb windows; days is a bit mask, bit 0 = Monday .. bit 6
// = Sunday, naming the day the window starts (start > end crosses midnight).
export function validDndSchedules(value){
  return Array.isArray(value)&&value.length<=8&&value.every(entry=>
    exact(entry,['enabled','start','end','days'])&&typeof entry.enabled==='boolean'&&
    timePattern.test(entry.start)&&timePattern.test(entry.end)&&entry.start!==entry.end&&
    Number.isInteger(entry.days)&&entry.days>=0&&entry.days<=127);
}
const minuteOfDay=text=>Number(text.slice(0,2))*60+Number(text.slice(3,5));
// Mirror of the native decision (core/dynamic_island/do_not_disturb) for the
// settings page status line; the native host stays authoritative.
export function doNotDisturbStatus(preferences,now=new Date()){
  const manual=!!preferences?.dndManual;
  let scheduled=false;
  if(preferences?.dndScheduleEnabled&&validDndSchedules(preferences.dndSchedules)){
    const weekday=(now.getDay()+6)%7,minute=now.getHours()*60+now.getMinutes();
    scheduled=preferences.dndSchedules.some(entry=>{
      if(!entry.enabled)return false;
      const start=minuteOfDay(entry.start),end=minuteOfDay(entry.end);
      const inMask=day=>(entry.days&(1<<day))!==0;
      if(start<end)return inMask(weekday)&&minute>=start&&minute<end;
      return minute>=start?inMask(weekday):minute<end&&inMask((weekday+6)%7);
    });
  }
  return {active:manual||scheduled,manual,scheduled};
}
export function validIslandNotificationValue(key,value){
  if(!Object.hasOwn(defaults,key))return false;
  if(key==='dndSchedules')return validDndSchedules(value);
  if(typeof defaults[key]==='boolean')return typeof value==='boolean';
  if(key==='sleepTime'||key==='offWorkTime')return typeof value==='string'&&/^(?:[01]\d|2[0-3]):[0-5]\d$/.test(value);
  if(key==='offWorkStyle')return value==='default'||value==='squidward';
  const range=ranges[key];return !!range&&Number.isInteger(value)&&value>=range[0]&&value<=range[1];
}
export function validIslandNotificationCommand(action,fields={}){
  if(['snapshot','reset','authorize','open-system-settings'].includes(action))return exact(fields,[]);
  return action==='set'&&exact(fields,['key','value'])&&validIslandNotificationValue(fields.key,fields.value);
}
export function normalizeIslandNotificationPreferences(value){
  if(!value||typeof value!=='object'||Array.isArray(value))return null;
  const keys=Object.keys(defaults),masters=['careEnabled','weatherEnabled','messagesEnabled'];
  const optionalKeys=['updateEnabled','messageCooldownSeconds','messagesSystem','messagesWeChatUia','batteryLowEnabled','batteryLowThreshold','batteryTieredAlerts','batteryFullEnabled','batteryConnectEnabled','dndManual','dndScheduleEnabled','dndAllowQQ','dndAllowWeChat','dndSchedules'];
  const requiredCurrent=keys.filter(key=>!optionalKeys.includes(key));
  const valueKeys=Object.keys(value);
  const current=requiredCurrent.every(key=>Object.hasOwn(value,key))&&valueKeys.every(key=>keys.includes(key));
  const legacyKeys=[...requiredCurrent.filter(key=>key!=='offWorkStyle'),...masters];
  const olderKeys=legacyKeys.filter(key=>key!=='offWorkEnabled'&&key!=='offWorkTime');
  const isLegacy=exact(value,legacyKeys)||exact(value,olderKeys);
  if(!current&&!isLegacy)return null;
  if(!Object.entries(value).every(([key,entry])=>masters.includes(key)?typeof entry==='boolean':validIslandNotificationValue(key,entry)))return null;
  const normalized={...defaults};
  for(const key of keys)if(Object.hasOwn(value,key))normalized[key]=value[key];
  normalized.dndSchedules=(normalized.dndSchedules??[]).map(entry=>({...entry}));
  if(!current){
    if(!value.careEnabled)for(const key of ['waterEnabled','standEnabled','sleepEnabled','offWorkEnabled'])normalized[key]=false;
    if(!value.weatherEnabled)for(const key of ['weatherSevere','weatherRain','weatherTemperatureDrop'])normalized[key]=false;
    if(!value.messagesEnabled)normalized.messagesQQ=normalized.messagesWeChat=normalized.messagesSystem=false;normalized.messagesWeChatUia=false;
  }
  return normalized;
}
export function validIslandNotificationState(m){
  const keys=['version','type','preferences','revision','loaded','result','saved','error','availability','receiving'];
  const runtime=m?.runtime;
  const preferences=normalizeIslandNotificationPreferences(m?.preferences);
  // Current native hosts report the QQ subscription mode. Older hosts omit it.
  // Keep both exact schemas, so an added unknown field is still rejected.
  const realtime=!!runtime&&Object.hasOwn(runtime,'qqRealtime');
  const hasSystem=!!runtime&&Object.hasOwn(runtime,'system');
  const runtimeKeys=['islandEnabled','care','weather','qq','wechat','system'];
  const runtimeValid=runtime===undefined||exact(runtime,[...runtimeKeys.filter(key=>hasSystem||key!=='system'),...(realtime?['qqRealtime']:[])])&&
    typeof runtime.islandEnabled==='boolean'&&['off','active','island-off'].includes(runtime.care)&&
    ['off','active','waiting','island-off'].includes(runtime.weather)&&
    ['disabled','package-required','access-required','denied','requesting','connected','attention','error'].includes(runtime.qq)&&
    ['disabled','starting','listening','error'].includes(runtime.wechat)&&
    (!hasSystem||['disabled','access-required','denied','connected','error'].includes(runtime.system))&&
    (!hasSystem||runtime.system!=='connected'||runtime.islandEnabled&&preferences?.messagesSystem)&&
    (!realtime||typeof runtime.qqRealtime==='boolean'&&(!runtime.qqRealtime||
      runtime.islandEnabled&&preferences?.messagesQQ))&&
    (!['connected','attention'].includes(runtime.qq)||runtime.islandEnabled&&preferences?.messagesQQ)&&
    (runtime.wechat!=='listening'||runtime.islandEnabled&&preferences?.messagesWeChat);
  return !!m&&exact(m,runtime===undefined?keys:[...keys,'runtime'])&&runtimeValid&&
    m.version===1&&m.type==='island-notifications-state'&&
    !!preferences&&
    Number.isSafeInteger(m.revision)&&m.revision>=0&&['fresh','loaded','failed'].includes(m.loaded)&&
    ['snapshot','applied'].includes(m.result)&&typeof m.saved==='boolean'&&['','load','save','invalid'].includes(m.error)&&
    ['not-connected','ready'].includes(m.availability)&&typeof m.receiving==='boolean'&&
    (runtime===undefined?m.availability==='not-connected'&&!m.receiving:
      m.receiving===(runtime.islandEnabled&&(['connected','attention'].includes(runtime.qq)&&preferences.messagesQQ||runtime.wechat==='listening'&&preferences.messagesWeChat||hasSystem&&runtime.system==='connected'&&preferences.messagesSystem))&&
      m.availability===(m.receiving?'ready':'not-connected'))&&
    (!m.saved||(m.result==='applied'&&!m.error&&m.loaded==='loaded'));
}
