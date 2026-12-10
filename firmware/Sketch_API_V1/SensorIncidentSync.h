#pragma once
#include "SensorIncidentLog.h"
namespace GrowSensors {
class IncidentSync {
 struct Ack {uint32_t id=0,failures=0,restarts=0;bool recovered=false;};
 Ack ack[6],captured;unsigned next=0,capturedSlot=0;bool hasCapture=false;
 const Incident* at(const IncidentLog& log,unsigned n)const{return n<2?&log.active[n]:&log.completed[n-2];}
public:
 const Incident* capture(const IncidentLog& log){
  hasCapture=false;
  for(unsigned offset=0;offset<6;offset++){
   unsigned slot=(next+offset)%6;const Incident* i=at(log,slot);const Ack& a=ack[slot];
   if(i->id&&(i->id!=a.id||i->failures!=a.failures||i->readerRestarts!=a.restarts||i->recovered!=a.recovered)){
    captured={i->id,i->failures,i->readerRestarts,i->recovered};capturedSlot=slot;hasCapture=true;next=(slot+1)%6;return i;
   }
  }return nullptr;
 }
 void acknowledge(){if(hasCapture)ack[capturedSlot]=captured;hasCapture=false;}
};
}
