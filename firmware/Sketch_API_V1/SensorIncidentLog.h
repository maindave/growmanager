#pragma once
#include <stdint.h>
namespace GrowSensors {
enum EventKind : uint8_t { Boot=1,RelayChanged,WifiChanged,CloudStarted,CloudFinished,ReadFailed,ReadRecovered,ReaderRestarted,ReadErrorChanged,DiagnosticCloudStarted,DiagnosticCloudFinished };
struct Observation { uint32_t now=0,epoch=0,heap=0; int16_t rssi=0; uint8_t wifi=0,relays=0,cloudStep=0; bool cloudActive=false; };
struct Event { uint32_t sequence=0,at=0,epoch=0; int32_t value=0; uint8_t kind=0,subject=0; };
struct Incident {
 uint32_t id=0,startedAt=0,startedEpoch=0,recoveredAt=0,recoveredEpoch=0,failures=0,readerRestarts=0;
 Observation observation; Event before[8];
 uint8_t sensor=0,gpio=0,firstError=0,lastError=0,beforeCount=0;
 uint16_t omittedBefore=0; bool hadPriorReading=false,recovered=false;
};
class IncidentLog {
public:
 static constexpr uint32_t WindowMs=120000;
 static constexpr unsigned RecentCapacity=48,CompletedCapacity=4;
 Event recent[RecentCapacity]; Incident active[2],completed[CompletedCapacity];
 uint32_t eventSequence=0,incidentSequence=0,evictedEvents=0,evictedIncidents=0;
 unsigned recentCount=0,recentNext=0,completedNext=0;
 bool seenValid[2]={false,false};
 void event(uint8_t kind,uint8_t subject,int32_t value,const Observation& o){
  if(recentCount<RecentCapacity)recentCount++;else evictedEvents++;
  Event& e=recent[recentNext];e={};e.sequence=++eventSequence;e.at=o.now;e.epoch=o.epoch;e.kind=kind;e.subject=subject;e.value=value;
  recentNext=(recentNext+1)%RecentCapacity;
 }
 void observe(unsigned sensor,uint8_t gpio,bool valid,uint8_t error,const Observation& o){
  if(sensor<1||sensor>2)return;
  Incident& i=active[sensor-1];
  if(valid){
   seenValid[sensor-1]=true;
   if(i.id){i.recovered=true;i.recoveredAt=o.now;i.recoveredEpoch=o.epoch;
    if(completed[completedNext].id)evictedIncidents++;
    completed[completedNext]=i;completedNext=(completedNext+1)%CompletedCapacity;
    event(ReadRecovered,sensor,i.failures,o);i={};
   }return;
  }
  if(!i.id){
   i={};i.id=++incidentSequence;i.sensor=sensor;i.gpio=gpio;i.startedAt=o.now;i.startedEpoch=o.epoch;i.firstError=error;i.lastError=error;i.observation=o;i.hadPriorReading=seenValid[sensor-1];
   for(unsigned n=0;n<recentCount;n++){
    const Event& e=recent[(recentNext+RecentCapacity-recentCount+n)%RecentCapacity];
    if(uint32_t(o.now-e.at)>WindowMs)continue;
    if(i.beforeCount==8){for(unsigned k=1;k<8;k++)i.before[k-1]=i.before[k];i.beforeCount--;i.omittedBefore++;}
    i.before[i.beforeCount++]=e;
   }
   event(ReadFailed,sensor,error,o);
  }else if(i.lastError!=error){event(ReadErrorChanged,sensor,error,o);i.lastError=error;}
  i.failures++;
 }
 void readerRestart(unsigned sensor,const Observation& o){
  if(sensor<1||sensor>2)return;
  Incident& i=active[sensor-1];
  if(i.id){i.readerRestarts++;if(i.readerRestarts==1)event(ReaderRestarted,sensor,1,o);}
 }
};
static_assert(sizeof(IncidentLog)<=3072,"Sensor incident log RAM budget exceeded");
}
