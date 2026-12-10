#include <cassert>
#include <cstdio>
#include "../firmware/Sketch_API_V1/SensorIncidentSync.h"
using namespace GrowSensors;
int main(){
 IncidentLog log;IncidentSync sync;Observation o;o.now=1000;
 assert(!sync.capture(log));
 log.observe(1,5,false,4,o);log.observe(2,14,false,4,o);
 auto first=sync.capture(log);assert(first&&first->sensor==1);sync.acknowledge();
 o.now+=5000;log.observe(1,5,false,4,o);
 auto second=sync.capture(log);assert(second&&second->sensor==2); // No starvation by a continually failing sensor 1.
 // Failure to deliver must not acknowledge this snapshot.
 auto retry=sync.capture(log);assert(retry);
 sync.acknowledge();
 bool foundSecond=false;for(int n=0;n<6;n++){auto i=sync.capture(log);if(i&&i->sensor==2)foundSecond=true;sync.acknowledge();}
 assert(foundSecond);
 o.now+=5000;log.observe(1,5,true,0,o);bool foundRecovery=false;
 for(int n=0;n<6;n++){auto i=sync.capture(log);if(i&&i->sensor==1&&i->recovered)foundRecovery=true;sync.acknowledge();}
 assert(foundRecovery);assert(!sync.capture(log));
 puts("Incident sync: bounded queue, both sensors, retry without acknowledgment and recovered episode delivery passed");
}
