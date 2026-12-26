import test from 'node:test';
import assert from 'node:assert/strict';
import {weekdayOfDay,weekOfDay,coursesOnDay,findNextCourse,validCourse,
  exportScheduleJson,parseScheduleJson,timeToMinute,minuteToTime,dateDays,dateValue,
  courseSchedulePage} from '../course-schedule.js';
import {initialState,reduce} from '../state.js';
import {createBridge} from '../bridge.js';

// 2026-09-07 is a Monday, day 20703 since 1970-01-01 (mirrors the C++ test).
const MONDAY=20703;
const course=(id,weekday,startMinute,endMinute,extra={})=>({id,name:'建筑设计',weekday,
  startMinute,endMinute,period:'',room:'',teacher:'',weekStart:1,weekEnd:16,parity:'every',...extra});
const schedule=()=>({semesterStartDay:MONDAY,remindEnabled:true,remindMinutes:15,courses:[
  course('mon-am',1,480,570),
  course('mon-odd',1,600,690,{parity:'odd'}),
  course('tue-even',2,480,570,{parity:'even',weekStart:2}),
  course('fri-late',5,840,930,{weekStart:3,weekEnd:4}),
]});

test('weekday and week arithmetic',()=>{
  assert.equal(weekdayOfDay(0),4);
  assert.equal(weekdayOfDay(MONDAY),1);
  assert.equal(weekdayOfDay(MONDAY+6),7);
  assert.equal(weekOfDay(schedule(),MONDAY),1);
  assert.equal(weekOfDay(schedule(),MONDAY+7),2);
  assert.equal(weekOfDay(schedule(),MONDAY-1),0);
  assert.equal(weekOfDay({...schedule(),semesterStartDay:0},MONDAY),0);
  assert.equal(dateDays('2026-09-07'),MONDAY);
  assert.equal(dateValue(MONDAY),'2026-09-07');
  assert.equal(dateDays('2026-02-30'),null);
  assert.equal(timeToMinute('08:30'),510);
  assert.equal(minuteToTime(510),'08:30');
  assert.equal(timeToMinute('25:00'),null);
});

test('today filtering honours parity and week range',()=>{
  const s=schedule();
  assert.deepEqual(coursesOnDay(s,MONDAY).map(c=>c.id),['mon-am','mon-odd']);
  assert.deepEqual(coursesOnDay(s,MONDAY+7).map(c=>c.id),['mon-am']);
  assert.deepEqual(coursesOnDay(s,MONDAY+1),[]);
  assert.deepEqual(coursesOnDay(s,MONDAY+8).map(c=>c.id),['tue-even']);
  assert.deepEqual(coursesOnDay(s,MONDAY+18).map(c=>c.id),['fri-late']);
  assert.deepEqual(coursesOnDay(s,MONDAY-7),[]);
  const unset={...s,semesterStartDay:0};
  assert.equal(coursesOnDay(unset,MONDAY+7).length,2);
});

test('next course across the day and the week',()=>{
  const s=schedule();
  assert.equal(findNextCourse(s,MONDAY,420).course.id,'mon-am');
  assert.equal(findNextCourse(s,MONDAY,420).minutesUntil,60);
  const during=findNextCourse(s,MONDAY,500);
  assert.equal(during.inProgress,true);
  assert.equal(findNextCourse(s,MONDAY,570).course.id,'mon-odd');
  const after=findNextCourse(s,MONDAY,700);
  assert.equal(after.course.id,'mon-am');
  assert.equal(after.daysAhead,7);
  assert.equal(findNextCourse({semesterStartDay:0,courses:[]},MONDAY,0),null);
});

test('course validation and JSON import/export',()=>{
  const s=schedule();
  assert.equal(validCourse(s.courses[0]),true);
  assert.equal(validCourse({...s.courses[0],weekday:8}),false);
  assert.equal(validCourse({...s.courses[0],endMinute:480}),false);
  assert.equal(validCourse({...s.courses[0],name:'  '}),false);
  const exported=exportScheduleJson(s);
  const parsed=parseScheduleJson(exported);
  assert.equal(parsed.courses.length,4);
  assert.equal(parsed.courses[1].parity,'odd');
  assert.equal(parseScheduleJson(''),null);
  assert.equal(parseScheduleJson('{"version":2}'),null);
  assert.equal(parseScheduleJson(exported.replace('"weekday": 1','"weekday": 9')),null);
});

test('settings page renders list, form and empty guidance',()=>{
  const state=initialState();
  state.courseScheduleStatus='idle';
  const empty=courseSchedulePage(state);
  assert.match(empty,/还没有录入课程/);
  assert.match(empty,/data-action="courseSchedule-save"/);
  assert.match(empty,/data-action="courseSchedule-export"/);
  state.courseSchedule={...state.courseSchedule,...schedule()};
  const page=courseSchedulePage(state);
  assert.match(page,/建筑设计/);
  assert.match(page,/courseSchedule-edit-0/);
  assert.match(page,/courseSchedule-remove-0/);
});

test('state reducer accepts courseSchedule-state',()=>{
  let state=initialState();
  state=reduce(state,{type:'host',message:{version:1,type:'courseSchedule-state',
    enabled:true,running:true,locked:false,material:'frosted-glass',materialStatus:'active',
    loadStatus:'loaded',error:'',width:400,height:190,result:'applied',saved:true,
    semesterStartDay:MONDAY,remindEnabled:true,remindMinutes:15,courses:schedule().courses}});
  assert.equal(state.courseSchedule.enabled,true);
  assert.equal(state.courseSchedule.courses.length,4);
  assert.equal(state.courseScheduleStatus,'saved');
  state=reduce(state,{type:'request',scope:'courseSchedule'});
  assert.equal(state.courseScheduleStatus,'saving');
});

test('bridge validates course schedule commands and state',()=>{
  const sent=[];
  const bridge=createBridge({postMessage:message=>sent.push(message),
    addEventListener:()=>{}});
  assert.equal(bridge.send('courseSchedule','enabled',true),true);
  assert.equal(bridge.send('courseSchedule','remindMinutes',15),true);
  assert.equal(bridge.send('courseSchedule','remindMinutes',121),false);
  assert.equal(bridge.send('courseSchedule','remove',1),true);
  assert.equal(bridge.send('courseSchedule','semesterStart',MONDAY),true);
  assert.equal(bridge.send('courseSchedule','upsert',JSON.stringify(schedule().courses[0])),true);
  assert.match(sent.at(-1),/^v1\|courseSchedule\|upsert\|[0-9a-f]+$/);
  assert.equal(bridge.send('courseSchedule','upsert',''),false);
  assert.equal(bridge.send('courseSchedule','bogus',1),false);
});
