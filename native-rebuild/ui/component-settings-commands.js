import {t} from './localization.js';
import {searchWeatherCities,selectWeatherLocation} from './weather.js';
import {isGeoWeatherCity} from './weather-location.js';

const selects={
  'clock-style':['clock','style'],'clock-material':['clock','material'],
  'calendar-theme':['calendar','theme'],'calendar-material':['calendar','material'],
  'performance-material':['performance','material'],'performance-style':['performance','style'],
  'deviceBattery-material':['deviceBattery','material'],'deviceBattery-style':['deviceBattery','style'],
  'deviceBattery-pollInterval':['deviceBattery','pollInterval'],
  'pomodoro-material':['pomodoro','material'],'pomodoro-style':['pomodoro','style'],
  'countdown-material':['countdown','material'],'countdown-style':['countdown','style'],
  'courseSchedule-material':['courseSchedule','material'],
  'countdown-preset':['countdown','preset'],'countdown-mode':['countdown','mode'],
  'moments-material':['moments','material'],'moments-style':['moments','style'],'spectrum-style':['spectrum','style'],
  'todayTodo-material':['todayTodo','material'],'almanac-material':['almanac','material'],
  'weather-material':['weather','material'],'weather-style':['weather','style'],'weather-city':['weather','city'],
  'organizer-material':['organizer','material'],'minimize-engine':['minimize','engine'],
  'taskbar-hide-behavior':['taskbar','hideBehavior'],'radial-material':['radial','material'],
  'dock-material':['dock','material'],'dynamicIsland-size':['dynamicIsland','size'],
  'dynamicIsland-material':['dynamicIsland','material'],
};
const dockRanges={
  'dock-icon-scale':'iconScale','dock-position':'position',
  'dock-position-offset':'positionOffset',
  'dock-bottom-offset':'bottomOffset','dock-icon-spacing':'iconSpacing',
};
import {countdownDays} from './countdown.js';
import {courseWeekdays,courseParities,minuteToTime,timeToMinute,dateDays,validCourse,
  exportScheduleJson,parseScheduleJson,newCourseId} from './course-schedule.js';
import {syncSettingsSelect} from './settings-frame.js';
const toggles={
  toggle:['clock','enabled','enabled'],
  ...Object.fromEntries(['calendar','performance','deviceBattery','spectrum','todayTodo','almanac','weather','pomodoro','countdown','courseSchedule','moments',
    'organizer','icons','taskbar','minimize','radial','dock'].map(scope=>[`${scope}-toggle`,[scope,'enabled','enabled']])),
  ...Object.fromEntries(['includeSystemBattery','showSleeping','showDisconnected','brandColors','autoDetectUnknown','pauseOnFullscreen','pauseOnMaximized'].map(key=>[`deviceBattery-${key}`,['deviceBattery',key,key]])),
  'pomodoro-autoStart':['pomodoro','autoStart','autoStart'],'pomodoro-sound':['pomodoro','sound','sound'],
  'countdown-yearly':['countdown','yearly','yearly'],
  'courseSchedule-remind':['courseSchedule','remind','remindEnabled'],
  'moments-shuffle':['moments','shuffle','shuffle'],
  'dock-reflection':['dock','reflection','reflection'],'dock-show-running':['dock','showRunning','showRunning'],
  ...Object.fromEntries(['animation','animateRestore','animateLaunch','animateClose'].map(key=>['dock-'+key,['dock',key,key]])),
  'dock-launchpad-enabled':['dock','launchpadEnabled','launchpadEnabled'],
  'organizer-show-names':['organizer','showNames','showNames'],
  'organizer-hover-magnify':['organizer','hoverMagnify','hoverMagnify'],
  'organizer-collect-new':['organizer','collectNew','collectNew'],
  'dock-show-start-menu':['dock','showStartMenu','showStartMenu'],
  'dock-system-tray':['dock','systemTray','systemTray'],
  'dock-show-notification-area':['dock','showNotificationArea','showNotificationArea'],
  'dock-show-status-network':['dock','showStatusNetwork','showStatusNetwork'],
  'dock-show-status-volume':['dock','showStatusVolume','showStatusVolume'],
  'dock-show-status-battery':['dock','showStatusBattery','showStatusBattery'],
  'dock-show-ime-indicator':['dock','showImeIndicator','showImeIndicator'],
  'dock-show-clock':['dock','showClock','showClock'],
  'dock-summon-enabled':['dock','summonEnabled','summonEnabled'],
  'icons-autoHide':['icons','autoHide','enableAutoHide'],'icons-restoreOnInput':['icons','restoreOnInput','showIconsOnAnyInput'],
  'taskbar-transparent':['taskbar','transparent','transparentTaskbar'],'taskbar-autoHide':['taskbar','autoHide','autoHideTaskbar'],
  ...Object.fromEntries(['restore','launch','multiMonitor','unhideTaskbar'].map(key=>[`minimize-${key}`,['minimize',key,key]])),
};
const resets=new Map(['calendar','performance','deviceBattery','spectrum','todayTodo','almanac','weather','courseSchedule',
  'organizer','icons','taskbar','minimize','radial','dock'].map(scope=>[`${scope}-reset`,scope]));

// Component intent only. The caller owns navigation, lifecycle and the request
// busy guard; the bridge remains authoritative for wire validation and ranges.
// resetGlass(scope): a page's restore-defaults also restores that component's
// liquid glass settings, which are kept apart from its other preferences.
// The course form's two selects are local until 保存课程 sends the course.
function courseFormSelect(id,value){
  const trigger=document.querySelector(`#${id}`);
  if(!trigger)return;
  trigger.dataset.value=value;
  syncSettingsSelect(document,id,value,id==='course-weekday'?courseWeekdays():courseParities(),false);
}
function fillCourseForm(course){
  const set=(id,value)=>{const input=document.querySelector(`#${id}`);if(input)input.value=value;};
  set('course-id',course?.id||'');
  set('course-name',course?.name||'');
  set('course-start',minuteToTime(course?.startMinute??480));
  set('course-end',minuteToTime(course?.endMinute??570));
  set('course-period',course?.period||'');
  set('course-room',course?.room||'');
  set('course-teacher',course?.teacher||'');
  set('course-week-start',String(course?.weekStart??1));
  set('course-week-end',String(course?.weekEnd??16));
  courseFormSelect('course-weekday',String(course?.weekday??1));
  courseFormSelect('course-parity',course?.parity||'every');
  const title=document.querySelector('[data-course-form-title]');
  if(title)title.textContent=course?t('编辑课程','Edit course'):t('添加课程','Add a course');
}
function readCourseForm(){
  const value=id=>document.querySelector(`#${id}`)?.value?.trim()??'';
  const course={
    id:value('course-id')||newCourseId(),
    name:value('course-name'),
    weekday:Number(document.querySelector('#course-weekday')?.dataset.value||'1'),
    startMinute:timeToMinute(value('course-start')),
    endMinute:timeToMinute(value('course-end')),
    period:value('course-period'),room:value('course-room'),teacher:value('course-teacher'),
    weekStart:Number(value('course-week-start')),weekEnd:Number(value('course-week-end')),
    parity:document.querySelector('#course-parity')?.dataset.value||'every',
  };
  return validCourse(course)?course:null;
}

export function createComponentSettingsCommands({getState,request,send,showNotice,resetGlass}) {
  return {
    select(id,value) {
      if(id==='course-weekday'||id==='course-parity'){courseFormSelect(id,value);return true;}
      if(Object.hasOwn(selects,id)){request(...selects[id],value);return true;}
      if(Object.hasOwn(dockRanges,id)){request('dock',dockRanges[id],Number(value));return true;}
      if(id==='dynamicIsland-layer') {
        if(['desktop','above'].includes(value))request('dynamicIsland','topmost',value==='above');
        return true;
      }
      return false;
    },
    action(action) {
      const state=getState();
      if(Object.hasOwn(toggles,action)){
        const [scope,key,property]=toggles[action];request(scope,key,!state[scope][property]);return true;
      }
      if(resets.has(action)){const scope=resets.get(action);request(scope,'reset');resetGlass?.(scope);return true;}
      if(action==='reset'){request('clock','reset');resetGlass?.('clock');return true;}
      if(action==='calendar-panelColor'||action==='calendar-textColor'||action==='calendar-highlightColor'){
        request('calendar',action.slice('calendar-'.length));return true;
      }
      // A native picker opens over this window; cancelling it changes nothing,
      // so these do not put the page into its saving state.
      // 时光: the system's file chooser opens over this window; cancelling it changes nothing.
      if(action==='moments-add'){send('moments','add');return true;}
      if(action==='moments-clear'){request('moments','clear');return true;}
      if(action==='courseSchedule-new'){fillCourseForm(null);return true;}
      if(action==='courseSchedule-save'){
        const course=readCourseForm();
        if(!course)showNotice(t('课程内容不完整：请填课程名，结束时间要晚于开始时间，周次在 1-30 内。',
          'The course is incomplete: a name is required, end must be after start, weeks within 1-30.'));
        else request('courseSchedule','upsert',JSON.stringify(course));
        return true;
      }
      const courseEdit=/^courseSchedule-edit-(\d+)$/.exec(typeof action==='string'?action:'');
      if(courseEdit){fillCourseForm(state.courseSchedule.courses[Number(courseEdit[1])]||null);return true;}
      const courseRemove=/^courseSchedule-remove-(\d+)$/.exec(typeof action==='string'?action:'');
      if(courseRemove){request('courseSchedule','remove',Number(courseRemove[1])+1);return true;}
      if(action==='courseSchedule-clear'){request('courseSchedule','clear');return true;}
      if(action==='courseSchedule-export'){
        const area=document.querySelector('#course-json');
        if(area){area.value=exportScheduleJson(state.courseSchedule);area.focus();area.select();
          navigator.clipboard?.writeText(area.value).catch(()=>{});
          showNotice(t('课程表 JSON 已生成并复制，可粘贴保存为 .json 文件。',
            'Course schedule JSON generated and copied; paste it into a .json file to keep.'));}
        return true;
      }
      if(action==='courseSchedule-import'){
        const text=document.querySelector('#course-json')?.value||'';
        if(!parseScheduleJson(text))showNotice(t('导入失败：JSON 格式或课程内容不合要求，未做任何更改。',
          'Import failed: the JSON or a course in it is invalid. Nothing was changed.'));
        else request('courseSchedule','import',text);
        return true;
      }
      const removed=/^moments-remove-(\d+)$/.exec(typeof action==='string'?action:'');
      if(removed){request('moments','remove',Number(removed[1]));return true;}
      // The tomato timer's buttons: they act on the timer and save nothing.
      if(typeof action==='string'&&action.startsWith('pomodoro-timer-')){send('pomodoro',action.slice('pomodoro-timer-'.length));return true;}
      if(['performance-color','spectrum-color','todayTodo-color','clock-color','clock-position','pomodoro-color','countdown-color','countdown-accent','countdown-edit'].includes(action)){
        const [scope,key]=action.split('-');send(scope,key);return true;
      }
      if(action==='clock-center'||action==='clock-centerHorizontal'){request('clock',action.slice('clock-'.length));return true;}
      // Which widget of the kind the page shows: nothing is saved by this.
      const instance=/^(weather|performance|almanac|calendar|clock|spectrum|organizer|pomodoro|countdown|moments|todayTodo)-instance-(\d+)$/.exec(typeof action==='string'?action:'');
      if(instance){send(instance[1],'instance',Number(instance[2]));return true;}
      if(action==='weather-location-settings'){send('weather','location-settings');return true;}
      if(action==='weather-location-retry'){send('weather','refresh');return true;}
      if(action==='deviceBattery-refresh'){send('deviceBattery','refresh');return true;}
      if (typeof action === 'string' && action.startsWith('weather-city-')) {
        const city = action.slice('weather-city-'.length);
        if (isGeoWeatherCity(city) && state.weatherStatus !== 'saving' && city !== state.weather.city) request('weather','city',city);
        return true;
      }
      if(action==='dock-summon-clear'){request('dock','summonShortcut',0);return true;}
      if(typeof action==='string'&&action.startsWith('dynamicIsland-')) {
        const key=action.slice('dynamicIsland-'.length);
        if(key==='toggle')request('dynamicIsland','enabled',!state.dynamicIsland.enabled);
        else if(key==='lock')request('dynamicIsland','locked',!state.dynamicIsland.locked);
        else if(['hideFullscreen','topmost','hover','autoHide','autoPopupEnabled'].includes(key))request('dynamicIsland',key,!state.dynamicIsland[key]);
        else if(['reset','resetAppearance','expand','collapse','focus','stopFocus'].includes(key)){
          request('dynamicIsland',key);
          if(key==='reset')resetGlass?.('dynamicIsland');
        }
        return true;
      }
      return false;
    },
    input(target) {
      if (target.matches('[data-weather-city-search]')) {
        searchWeatherCities(target);
        return true;
      }
      if(target.matches('[data-setting-slider],[data-setting-number]'))return true;
      const range=target.closest?.('[data-dock-range],[data-organizer-range]');
      if(!range)return false;
      const value=range.valueAsNumber,output=range.closest('[data-setting-range]')?.querySelector('output');
      if(Number.isInteger(value)) {
        const unit=range.dataset.rangeUnit||'';
        if(output)output.textContent=`${value}${unit}`;
        range.setAttribute('aria-valuetext',`${value}${unit}`);
        const min=Number(range.min),max=Number(range.max);
        if(Number.isFinite(min)&&Number.isFinite(max)&&max>min)
          range.style.setProperty('--range-progress',`${((value-min)/(max-min))*100}%`);
      }
      return true;
    },
    change(target) {
      if(target.matches('[data-weather-location]')) {
        selectWeatherLocation(target,getState(),request);
        return true;
      }
      if(target.matches('[data-setting-slider],[data-setting-number]'))return true;
      if(target.matches('[data-course-semester-start]')){
        if(!target.value)request('courseSchedule','semesterStart',0);
        else{const days=dateDays(target.value);
          if(days!==null)request('courseSchedule','semesterStart',days);}
        return true;
      }
      if(target.matches('[data-course-remind-minutes]')){
        const minutes=target.valueAsNumber;
        if(Number.isInteger(minutes)&&minutes>=1&&minutes<=120)
          request('courseSchedule','remindMinutes',minutes);
        else{target.value=String(getState().courseSchedule.remindMinutes);
          showNotice(t('提前分钟需要填写 1 到 120 的整数','Minutes before must be an integer between 1 and 120.'));}
        return true;
      }
      if(target.matches('[data-course-import-file]')){
        const file=target.files?.[0];
        if(file)file.text().then(text=>{
          if(!parseScheduleJson(text))showNotice(t('导入失败：文件里的 JSON 或课程内容不合要求，未做任何更改。',
            'Import failed: the JSON or a course in it is invalid. Nothing was changed.'));
          else request('courseSchedule','import',text);
        }).catch(()=>showNotice(t('导入失败：读不到这个文件。','Import failed: the file could not be read.')));
        target.value='';
        return true;
      }
      if(target.matches('[data-countdown-date]')){
        const days=countdownDays(target.value);
        if(days!==null)request('countdown','date',days);
        return true;
      }
      const value=target.valueAsNumber,state=getState();
      if(target.matches('[data-organizer-range]')){
        const key=target.dataset.numericKey;
        const [min,max]=key==='iconSpacing'?[0,24]:[50,200];
        if(Number.isInteger(value)&&value>=min&&value<=max)request('organizer',key,value);
        return true;
      }
      if(target.matches('[data-dock-range]')) {
        const key=dockRanges[target.id];
        if(key&&Number.isInteger(value))request('dock',key,value);
        return true;
      }
      if(['minimize-durationMs','minimize-unhideDurationMs'].includes(target.id)) {
        const key=target.id.slice('minimize-'.length);
        const min=key==='durationMs'?50:0,max=key==='durationMs'?2000:5000;
        if(state.minimizeStatus==='saving'||state.minimizeStatus==='loading')return true;
        if(Number.isInteger(value)&&value>=min&&value<=max)request('minimize',key,value);
        else {
          target.value=String(state.minimize[key]);
          showNotice(t(`${key==='durationMs'?'动画时长':'任务栏显示时长'}需要填写 ${min} 到 ${max} 毫秒的整数`,
            `${key==='durationMs'?'Animation duration':'Taskbar display duration'} must be an integer between ${min} and ${max} milliseconds.`));
        }
        return true;
      }
      if(target.id==='icons-delay') {
        if(Number.isInteger(value)&&value>=3&&value<=60)request('icons','delay',value);
        else {
          target.value=String(state.icons.autoHideDelay);
          showNotice(t('自动隐藏延迟需要填写 3 到 60 秒的整数','Auto-hide delay must be an integer between 3 and 60 seconds.'));
        }
        return true;
      }
      if(target.id==='clock-style'){request('clock','style',target.value);return true;}
      return false;
    },
  };
}
