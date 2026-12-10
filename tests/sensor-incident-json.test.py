from pathlib import Path
import subprocess,tempfile,json
root=Path(__file__).resolve().parents[1]
s=(root/'firmware/Sketch_API_V1/Sketch_API_V1.ino').read_text()
actual=s.split('const char* sensorDiagnosticError(uint8_t error) {',1)[1].split('void loadSensorDiagnosticPairing()',1)[0]
actual+='String sensorDiagnosticCloudStatus(){return \"{\\\"configured\\\":false}\";}\nvoid appendDiagnosticHealth(String& json){json+=\",\\\"sensors\\\":[]\";}\n'
actual+='void handleSensorIncidents()'+s.split('void handleSensorIncidents()',1)[1].split('void handleApiDiagnostics()',1)[0]
code='''#include <string>
#include <cstdio>
#include <iostream>
#include "SensorIncidentLog.h"
using String=std::string;
struct SensorJsonWriter {String* text=nullptr;void send(const char*);};
String pinToString(int gpio){return gpio==5?"D15":"D13";}
struct Server {std::string out;bool chunkedResponseModeStart(int,const char*){return true;}void sendContent(const char* s){out+=s;}void sendContent(const std::string& s){out+=s;}void chunkedResponseFinalize(){}}server;
void addCORS(){} unsigned long millis(){return 2000;}unsigned long cloudUtcEpoch(){return 1800000000;}
unsigned long environmentBootId=123;const char* firmwareVersion="test";GrowSensors::IncidentLog sensorIncidentLog;
const char* sensorDiagnosticError(uint8_t error) {'''+actual+'''
int main(){GrowSensors::Observation o;o.now=1000;o.epoch=1800000000;o.heap=17000;o.wifi=3;o.rssi=-55;
for(int n=0;n<50;n++)sensorIncidentLog.event(GrowSensors::RelayChanged,1,n%2,o);
sensorIncidentLog.observe(1,5,false,4,o);o.now=1500;sensorIncidentLog.observe(2,14,false,6,o);
handleSensorIncidents();std::cout<<server.out;}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.cpp').write_text(code);subprocess.run(['clang++','-std=c++17','-I'+str(root/'firmware/Sketch_API_V1'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 data=json.loads(subprocess.check_output([str(p/'test')]))
 assert data['powerCycleSupported'] is False and data['bootId']==123
 assert len(data['recentEvents'])==48 and len(data['incidents'])==2
 assert data['incidents'][0]['pin']=='D15' and data['incidents'][1]['pin']=='D13'
 assert len(data['incidents'][0]['before'])==8 and data['incidents'][0]['omittedBefore']==40
 assert data['incidents'][0]['firstError']=='response_high_timeout'
print('Actual streaming endpoint: bounded JSON, both sensors, exact pin labels and explicit power-cycle limitation passed')
