import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsSelect,syncSettingsSelect,settingsReset,settingsGroup} from './settings-frame.js';
import {settingsWidgetSize,syncWidgetSize} from './settings-range.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

// 课程表: courses entered by hand, today's list on the desktop, an island
// reminder before class. The pure helpers mirror core/course_schedule so the
// settings page preview and the desktop widget agree.

export const courseWeekdays=()=>[1,2,3,4,5,6,7].map(day=>[String(day),
  t(['星期一','星期二','星期三','星期四','星期五','星期六','星期日'][day-1],
    ['Monday','Tuesday','Wednesday','Thursday','Friday','Saturday','Sunday'][day-1])]);
export const courseParities=()=>[['every',t('每周','Every week')],['odd',t('单周','Odd weeks')],
  ['even',t('双周','Even weeks')]];
const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],
  ['acrylic',t('亚克力材质','Acrylic')],['none',t('无材质','No material')]];

export const minuteToTime=minute=>`${String(Math.floor(minute/60)).padStart(2,'0')}:${String(minute%60).padStart(2,'0')}`;
export function timeToMinute(value){
  const match=/^(\d{2}):(\d{2})$/.exec(value||'');
  if(!match)return null;
  const minute=Number(match[1])*60+Number(match[2]);
  return minute>=0&&minute<=1440?minute:null;
}
// Days since 1970-01-01 for a local calendar date, and back for a date input.
export const dayNumber=(year,month,day)=>Math.round(Date.UTC(year,month-1,day)/86400000);
export const todayNumber=(now=new Date())=>dayNumber(now.getFullYear(),now.getMonth()+1,now.getDate());
export const dateValue=days=>Number.isInteger(days)&&days>0?new Date(days*86400000).toISOString().slice(0,10):'';
export function dateDays(value){
  const match=/^(\d{4})-(\d{2})-(\d{2})$/.exec(value||'');
  if(!match)return null;
  const days=dayNumber(Number(match[1]),Number(match[2]),Number(match[3]));
  return days>0&&dateValue(days)===value?days:null;
}
// 1=Monday .. 7=Sunday; 1970-01-01 (day 0) was a Thursday.
export const weekdayOfDay=day=>(((day+3)%7)+7)%7+1;
export function weekOfDay(schedule,day){
  if(!schedule.semesterStartDay)return 0;
  return Math.floor((day-schedule.semesterStartDay)/7)+1;
}
export function runsInWeek(course,week){
  if(week===0)return true;
  if(week<course.weekStart||week>course.weekEnd)return false;
  if(course.parity==='odd')return week%2===1;
  if(course.parity==='even')return week%2===0;
  return true;
}
export function coursesOnDay(schedule,day){
  const week=weekOfDay(schedule,day);
  if(schedule.semesterStartDay&&week<1)return [];
  return schedule.courses
    .filter(course=>course.weekday===weekdayOfDay(day)&&runsInWeek(course,week))
    .sort((a,b)=>a.startMinute-b.startMinute);
}
export function findNextCourse(schedule,day,minuteOfDay){
  for(let ahead=0;ahead<=14;ahead++){
    for(const course of coursesOnDay(schedule,day+ahead)){
      if(ahead===0&&minuteOfDay>=course.endMinute)continue;
      return {course,daysAhead:ahead,minutesUntil:ahead*1440+course.startMinute-minuteOfDay,
        inProgress:ahead===0&&minuteOfDay>=course.startMinute};
    }
  }
  return null;
}
const textBytes=value=>new TextEncoder().encode(value).length;
export function validCourse(course){
  return !!course&&typeof course.id==='string'&&/^[A-Za-z0-9-]{1,64}$/.test(course.id)&&
    typeof course.name==='string'&&course.name.trim()!==''&&textBytes(course.name)<=120&&
    ['period','room','teacher'].every(key=>typeof course[key]==='string'&&textBytes(course[key])<=120)&&
    Number.isInteger(course.weekday)&&course.weekday>=1&&course.weekday<=7&&
    Number.isInteger(course.startMinute)&&Number.isInteger(course.endMinute)&&
    course.startMinute>=0&&course.startMinute<course.endMinute&&course.endMinute<=1440&&
    Number.isInteger(course.weekStart)&&Number.isInteger(course.weekEnd)&&
    course.weekStart>=1&&course.weekStart<=course.weekEnd&&course.weekEnd<=30&&
    ['every','odd','even'].includes(course.parity);
}
export function exportScheduleJson(schedule){
  return JSON.stringify({version:1,semesterStartDay:schedule.semesterStartDay||0,
    remindEnabled:!!schedule.remindEnabled,remindMinutes:schedule.remindMinutes||15,
    courses:schedule.courses},null,2);
}
// Returns the parsed schedule, or null when anything is off: an import never
// silently drops entries. The host validates again before saving.
export function parseScheduleJson(text){
  if(typeof text!=='string'||!text.trim()||textBytes(text)>256*1024)return null;
  let value;
  try{value=JSON.parse(text);}catch{return null;}
  if(!value||typeof value!=='object'||Array.isArray(value)||value.version!==1||
     !Number.isInteger(value.semesterStartDay)||value.semesterStartDay<0||value.semesterStartDay>2932896||
     typeof value.remindEnabled!=='boolean'||
     !Number.isInteger(value.remindMinutes)||value.remindMinutes<1||value.remindMinutes>120||
     !Array.isArray(value.courses)||value.courses.length>200)return null;
  const ids=new Set();
  for(const course of value.courses){
    if(!validCourse(course)||ids.has(course.id))return null;
    ids.add(course.id);
  }
  return value;
}
export const newCourseId=()=>`c${Date.now().toString(36)}${Math.floor(Math.random()*1e6).toString(36)}`;

export function courseScheduleStatus(state){
  if(state.courseScheduleStatus==='saving')return '';
  if(state.courseScheduleStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.courseScheduleStatus==='unavailable')
    return t('桌面宿主未连接，课程表设置未保存','Desktop host disconnected. Course schedule settings were not saved.');
  if(state.courseScheduleStatus==='error')return {
    runtime:t('课程表启动失败，请检查安装文件','Could not start the course schedule. Check the installation files.'),
    layer:t('无法把课程表放到桌面层，可能有更高权限的覆盖窗口；请关闭后重试','Could not place the course schedule on the desktop layer. A higher-privilege overlay may block it; close it and try again.'),
    save:t('课程表保存失败（课程内容可能不合要求），已恢复此前设置，请检查后重试','Could not save the course schedule (a course may be invalid). Previous settings restored.'),
    rollback:t('课程表恢复失败，请重新启用组件','Could not restore the course schedule. Enable it again.'),
  }[state.courseScheduleError]||t('课程表配置读取失败，当前使用默认设置；尚未保存','Could not load course schedule settings. Using defaults; not yet saved.');
  if(state.courseScheduleLoadStatus==='recovered')
    return t('已从备份恢复课程表配置，尚未保存到主配置','Course schedule settings restored from backup; not yet saved to the main configuration.');
  if(state.courseScheduleMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  return '';
}
export function courseScheduleNotice(state,{previousStatus,hasInlineStatus=false}={}){
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.courseScheduleStatus))
    return courseScheduleStatus(state);
  if(state.courseScheduleStatus==='saved'&&previousStatus==='saving')
    return t('课程表设置已应用并保存','Course schedule settings applied and saved');
  return null;
}

function summaryLine(p,now=new Date()){
  const day=todayNumber(now),minute=now.getHours()*60+now.getMinutes();
  const week=weekOfDay(p,day),today=coursesOnDay(p,day),next=findNextCourse(p,day,minute);
  if(!p.courses.length)
    return t('还没有录入课程：在下面添加，或导入 JSON，然后打开上方开关放到桌面。',
      'No courses yet: add one below or import JSON, then switch the widget on above.');
  if(p.semesterStartDay&&week<1)return t('还没开学，开学后桌面显示今日课程。','The semester has not started yet.');
  const head=week>0?t(`第 ${week} 周 · 今天 ${today.length} 节课`,`Week ${week} · ${today.length} classes today`)
    :t(`今天 ${today.length} 节课（未设开学日期，单双周未生效）`,`${today.length} classes today (no semester start set)`);
  if(!next)return `${head} · ${t('接下来没有课了','no more classes coming up')}`;
  const when=next.inProgress?t('上课中','in class now')
    :next.daysAhead===0?t(`下一节 ${minuteToTime(next.course.startMinute)}`,`next at ${minuteToTime(next.course.startMinute)}`)
    :t(`下一节在 ${next.daysAhead} 天后 ${minuteToTime(next.course.startMinute)}`,
        `next in ${next.daysAhead} day(s) at ${minuteToTime(next.course.startMinute)}`);
  return `${head} · ${next.course.name} ${when}`;
}
function courseList(p,disabled){
  if(!p.courses.length)
    return `<div class="setting-row"><label>${t('暂无课程','No courses yet')}</label></div>`;
  const sorted=p.courses.map((course,index)=>({course,index}))
    .sort((a,b)=>a.course.weekday-b.course.weekday||a.course.startMinute-b.course.startMinute);
  const parityLabel=parity=>parity==='odd'?t('单周','odd'):parity==='even'?t('双周','even'):t('每周','weekly');
  return sorted.map(({course,index})=>{
    const meta=[courseWeekdays()[course.weekday-1][1],
      `${minuteToTime(course.startMinute)}-${minuteToTime(course.endMinute)}`,
      course.period,course.room,course.teacher,
      t(`第${course.weekStart}-${course.weekEnd}周`,`weeks ${course.weekStart}-${course.weekEnd}`),
      parityLabel(course.parity)].filter(Boolean).join(' · ');
    return `<div class="setting-row course-row"><label><strong>${h(course.name)}</strong><br><small>${h(meta)}</small></label>`+
      `<div class="course-row-actions">`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-edit-${index}" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('编辑','Edit')}</span></button>`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-remove-${index}" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('删除','Delete')}</span></button>`+
      `</div></div>`;
  }).join('');
}
const field=(id,label,inner)=>`<div class="setting-row"><label for="${id}">${label}</label>${inner}</div>`;
const textInput=(id,placeholder,disabled,maxlength=60)=>
  `<input id="${id}" class="course-input" type="text" maxlength="${maxlength}" placeholder="${h(placeholder)}" ${disabled?'disabled':''}>`;

export function courseSchedulePage(state,tab='settings'){
  const description=t('在桌面显示今日课程与下一节课，上课前可通过灵动岛提醒。',
    'Show today’s courses and the next class on your desktop, with an island reminder before class.');
  const disabled=state.courseScheduleStatus==='saving',p=state.courseSchedule;
  const body=tab==='settings'?
    settingsGroup(`<div class="setting-row"><label data-course-summary>${h(summaryLine(p))}</label></div>`,
      t('今日','Today'))+
    settingsGroup(`<div data-course-list>${courseList(p,disabled)}</div>`,t('全部课程','All courses'))+
    settingsGroup(
      `<input type="hidden" id="course-id" value="">`+
      field('course-name',t('课程名','Course name'),textInput('course-name',t('如 建筑设计','e.g. Architectural design'),disabled))+
      field('course-weekday',t('星期','Weekday'),settingsSelect('course-weekday',t('星期','Weekday'),'1',courseWeekdays(),disabled))+
      field('course-start',t('开始时间','Start'),`<input id="course-start" class="course-input" type="time" value="08:00" ${disabled?'disabled':''}>`)+
      field('course-end',t('结束时间','End'),`<input id="course-end" class="course-input" type="time" value="09:30" ${disabled?'disabled':''}>`)+
      field('course-period',t('节次（可选）','Period (optional)'),textInput('course-period',t('如 1-2节','e.g. periods 1-2'),disabled))+
      field('course-room',t('教室（可选）','Room (optional)'),textInput('course-room',t('如 建馆301','e.g. Building A 301'),disabled))+
      field('course-teacher',t('教师（可选）','Teacher (optional)'),textInput('course-teacher','',disabled))+
      field('course-week-start',t('起始周','First week'),`<input id="course-week-start" class="course-input" type="number" min="1" max="30" value="1" ${disabled?'disabled':''}>`)+
      field('course-week-end',t('结束周','Last week'),`<input id="course-week-end" class="course-input" type="number" min="1" max="30" value="16" ${disabled?'disabled':''}>`)+
      field('course-parity',t('单双周','Odd/even weeks'),settingsSelect('course-parity',t('单双周','Odd/even weeks'),'every',courseParities(),disabled))+
      `<div class="setting-row"><label data-course-form-title>${t('添加课程','Add a course')}</label><div class="course-row-actions">`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-new" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('新建','New')}</span></button>`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-save" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('保存课程','Save course')}</span></button>`+
      `</div></div>`,
      t('添加 / 编辑课程','Add / edit a course'))+
    settingsGroup(
      field('course-semester-start',t('开学日期（第1周周一）','Semester start (Monday of week 1)'),
        `<input id="course-semester-start" class="course-input" type="date" data-course-semester-start value="${h(dateValue(p.semesterStartDay))}" ${disabled?'disabled':''}>`)+
      `<div class="setting-row"><label>${t('上课前灵动岛提醒','Island reminder before class')}</label>${toggle(p.remindEnabled,t('上课前灵动岛提醒','Island reminder before class'),'courseSchedule-remind',disabled)}</div>`+
      field('course-remind-minutes',t('提前分钟','Minutes before'),
        `<input id="course-remind-minutes" class="course-input" type="number" min="1" max="120" data-course-remind-minutes value="${p.remindMinutes}" ${disabled?'disabled':''}>`),
      t('学期与提醒','Semester and reminder'))+
    settingsGroup(
      `<div class="setting-row course-json-row"><textarea id="course-json" class="course-json" rows="6" spellcheck="false" placeholder="${h(t('导出的 JSON 会出现在这里；导入时把 JSON 粘贴到这里，或选择文件。','Exported JSON appears here; paste JSON here to import, or choose a file.'))}" ${disabled?'disabled':''}></textarea></div>`+
      `<div class="setting-row"><label>${t('导入会替换全部课程','Import replaces all courses')}</label><div class="course-row-actions">`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-export" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('导出 JSON','Export JSON')}</span></button>`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-import" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('导入 JSON','Import JSON')}</span></button>`+
      `<label class="settings-reset-button course-file-label"><span class="settings-reset-button__label">${t('选择文件导入','Import from file')}</span><input type="file" accept=".json,application/json" data-course-import-file hidden ${disabled?'disabled':''}></label>`+
      `<button type="button" class="settings-reset-button" data-action="courseSchedule-clear" ${disabled?'disabled':''}><span class="settings-reset-button__label">${t('清空课程','Clear all')}</span></button>`+
      `</div></div>`,
      t('导入 / 导出','Import / export'))+
    settingsGroup(
      `<div class="setting-row">${settingsWidgetSize('courseSchedule-size',p.width??400,400,disabled,'courseSchedule')}</div>`+
      field('courseSchedule-material',t('材质设置','Material'),
        settingsSelect('courseSchedule-material',t('材质设置','Material'),p.material,materials(),disabled)),
      t('外观','Appearance'))+
    glassSettingsSection('courseSchedule')+
    settingsReset('courseSchedule-reset',disabled):
    `<div class="settings-details"><h3>${t('功能说明','About this widget')}</h3><p>${h(description)}</p>
      <p>${t('课程手动录入：星期、起止时间（节次可写在「节次」里）、教室、教师、周次范围和单双周。设置开学日期（第1周周一）后，周次与单双周才会生效；不设时按星期显示全部课程。','Courses are entered by hand: weekday, start and end time (the period label is free text), room, teacher, week range and odd/even weeks. Set the semester start (Monday of week 1) for week ranges and odd/even filtering; without it, courses show by weekday alone.')}</p>
      <p>${t('桌面组件默认关闭，录入课程后打开开关即可；开启后上课前会在灵动岛提醒（需灵动岛开启）。导入 JSON 会替换全部课程，导出可备份或换机。','The widget is off by default; switch it on after entering courses. While it is on, the island reminds you before class (the island itself must be on). Importing JSON replaces all courses; export to back up or move machines.')}</p>
    </div>`;
  return settingsFrame({title:t('课程表','Course schedule'),description,tab,body,
    status:courseScheduleStatus(state),error:state.courseScheduleStatus==='error',scope:'courseSchedule'});
}
export function syncCourseScheduleControls(root,state){
  const disabled=state.courseScheduleStatus==='saving',p=state.courseSchedule;
  root.querySelectorAll('[data-action="courseSchedule-toggle"]').forEach(button=>{
    button.classList.toggle('checked',p.enabled);button.setAttribute('aria-checked',String(p.enabled));
    button.disabled=disabled;
  });
  root.querySelectorAll('[data-action="courseSchedule-remind"]').forEach(button=>{
    button.classList.toggle('checked',p.remindEnabled);
    button.setAttribute('aria-checked',String(p.remindEnabled));button.disabled=disabled;
  });
  const summary=root.querySelector('[data-course-summary]');
  if(summary)summary.textContent=summaryLine(p);
  const list=root.querySelector('[data-course-list]');
  if(list)list.innerHTML=courseList(p,disabled);
  const semester=root.querySelector('[data-course-semester-start]');
  if(semester){semester.disabled=disabled;
    if(semester.ownerDocument.activeElement!==semester)semester.value=dateValue(p.semesterStartDay);}
  const remind=root.querySelector('[data-course-remind-minutes]');
  if(remind){remind.disabled=disabled;
    if(remind.ownerDocument.activeElement!==remind)remind.value=String(p.remindMinutes);}
  syncSettingsSelect(root,'courseSchedule-material',p.material,materials(),disabled);
  syncWidgetSize(root,'courseSchedule-size',p.width??400,400,disabled);
  const reset=root.querySelector('[data-action="courseSchedule-reset"]');if(reset)reset.disabled=disabled;
  const status=root.querySelector('[data-settings-scope="courseSchedule"] .status');
  if(status){status.textContent=courseScheduleStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.courseScheduleStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.courseScheduleStatus==='error');}
}
