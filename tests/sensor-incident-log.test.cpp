#include <cassert>
#include <cstdio>
#include "../firmware/Sketch_API_V1/SensorIncidentLog.h"
using namespace GrowSensors;
int main(){
 IncidentLog log;Observation o;o.now=1000;o.epoch=1800000000;o.heap=20000;o.wifi=3;
 log.event(RelayChanged,3,0,o);log.observe(1,5,true,0,o);
 o.now=2000;log.observe(1,5,false,4,o);
 assert(log.active[0].id==1&&log.active[0].hadPriorReading);
 assert(log.active[0].beforeCount==1&&log.active[0].before[0].kind==RelayChanged);
 const uint32_t first=log.active[0].startedAt;
 o.now=7000;log.observe(1,5,false,4,o);log.readerRestart(1,o);
 assert(log.active[0].startedAt==first&&log.active[0].failures==2&&log.active[0].readerRestarts==1);
 // Repeated failures/restarts do not overwrite frozen pre-failure context.
 for(int n=0;n<200;n++){o.now+=5000;log.observe(1,5,false,4,o);log.readerRestart(1,o);}
 assert(log.active[0].beforeCount==1&&log.active[0].before[0].kind==RelayChanged);
 // Keep the active sensor 1 incident while sensor 2 repeatedly loses/recovers.
 for(int n=0;n<10;n++){o.now+=5000;log.observe(2,14,false,6,o);o.now+=5000;log.observe(2,14,true,0,o);}
 assert(log.active[0].id==1&&log.evictedIncidents==6);
 o.now+=5000;log.observe(1,5,true,0,o);assert(!log.active[0].id);
 const Incident& recovered=log.completed[(log.completedNext+3)%4];assert(recovered.recovered&&recovered.sensor==1&&recovered.failures==202);
 IncidentLog startup;startup.observe(1,5,false,4,o);assert(!startup.active[0].hadPriorReading);
 IncidentLog bounded;o.now=1000;for(int n=0;n<12;n++){o.now+=100;bounded.event(RelayChanged,1,n%2,o);}bounded.observe(1,5,false,4,o);assert(bounded.active[0].beforeCount==8&&bounded.active[0].omittedBefore==4);
 IncidentLog wrap;o.now=UINT32_MAX-1000;wrap.event(RelayChanged,1,1,o);o.now=100;wrap.observe(1,5,false,4,o);assert(wrap.active[0].beforeCount==1);
 IncidentLog old;o.now=10;old.event(RelayChanged,1,1,o);o.now=120011;old.observe(1,5,false,4,o);assert(old.active[0].beforeCount==0);
 printf("Sensor incident log: frozen context, bounded RAM, independent sensors, recovery and millis rollover passed (%zu bytes)\n",sizeof(IncidentLog));
}
