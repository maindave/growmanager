from pathlib import Path
import subprocess,tempfile,json
root=Path(__file__).resolve().parents[1];s=(root/'firmware/Sketch_API_V1/Sketch_API_V1.ino').read_text()
serialization='const char* sensorDiagnosticError(uint8_t error) {'+s.split('const char* sensorDiagnosticError(uint8_t error) {',1)[1].split('void loadSensorDiagnosticPairing()',1)[0]
health='void appendDiagnosticHealth(String& json){'+s.split('void appendDiagnosticHealth(String& json){',1)[1].split('void runSensorDiagnosticCloud()',1)[0]
upload='void runSensorDiagnosticCloud()'+s.split('void runSensorDiagnosticCloud()',1)[1].split('void handleSensorIncidents()',1)[0]
code=r'''#include <string>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <cassert>
#include <cmath>
#include <type_traits>
#include "SensorIncidentSync.h"
#include "JsonValidity.h"
#define F(x) x
struct String {
 std::string s;String(){}String(const char* v):s(v){}String(const std::string& v):s(v){}
 template<class T,typename std::enable_if<std::is_integral<T>::value,int>::type=0>String(T v):s(std::to_string(v)){}
 bool reserve(size_t n){s.reserve(n);return true;}size_t length()const{return s.size();}const char* c_str()const{return s.c_str();}void setCharAt(size_t n,char v){s[n]=v;}
 bool concat(const String& v){s+=v.s;return true;}
 String& operator+=(const char* v){s+=v;return *this;}String& operator+=(char v){s+=v;return *this;}String& operator+=(const String& v){s+=v.s;return *this;}
 template<class T,typename std::enable_if<std::is_integral<T>::value,int>::type=0>String& operator+=(T v){s+=std::to_string(v);return *this;}
 friend String operator+(const String&a,const String&b){return String(a.s+b.s);}
};
struct SensorJsonWriter{String* text=nullptr;void send(const char*);};
String pinToString(int v){return v==5?"D15":"D13";}
struct Server{void sendContent(const char*){}}server;
uint32_t clockMs=10000;uint32_t millis(){return clockMs;}uint32_t cloudUtcEpoch(){return 1800000000;}
struct Wifi{int status(){return 3;}}WiFi;const int WL_CONNECTED=3;
struct Transport{bool on=false;int result=0;std::string request;bool active(){return on;}void poll(){on=false;}bool start(const char*,String&& r,uint32_t){request=r.s;on=true;return true;}}cloudTransport;
namespace GrowCloud {bool expired(uint32_t now,uint32_t at,uint32_t gap){return uint32_t(now-at)>=gap;}uint32_t retryDelay(uint32_t){return 60000;}}
GrowSensors::IncidentLog sensorIncidentLog;GrowSensors::IncidentSync sensorIncidentSync;
struct Pair{uint32_t magic=0;char workspace[37]={},device[81]={},token[65]={};}sensorDiagnosticPairing;
bool sensorCloudInFlight=false,sensorCloudBlocked=false,sensorCloudAttempted=false,sensorCloudHadSuccess=false,cloudWorking=false,cloudSchedulerReady=true,cloudWasActive=false;
uint32_t sensorCloudLastAttempt=0,sensorCloudLastSuccess=0,sensorCloudFailures=0,environmentBootId=123;int sensorCloudLastResult=0;
const char* cloudHost="example.test";const char* cloudPublishableKey="test-key";const char* firmwareVersion="test";
float latestTemperature=NAN,latestTemperatureSala2=24.5,latestHumidity=NAN,latestHumiditySala2=60;
uint32_t dhtReadCount=10,dhtSala2ReadCount=11,dhtSuccessCount=0,dhtSala2SuccessCount=11,dhtFailureCount=10,dhtSala2FailureCount=0;
bool supervisedSensorFresh(unsigned n){return n==2;}void sensorDiagnosticEvent(unsigned,unsigned,int){}
'''+serialization+health+upload+r'''
int main(){
 runSensorDiagnosticCloud();assert(cloudTransport.request.empty());
 sensorDiagnosticPairing.magic=0x53494C31;strcpy(sensorDiagnosticPairing.workspace,"11111111-1111-1111-1111-111111111111");strcpy(sensorDiagnosticPairing.device,"192.168.1.25");memset(sensorDiagnosticPairing.token,'a',64);
 GrowSensors::Observation o;o.now=1000;o.epoch=1800000000;
 sensorIncidentLog.observe(1,5,false,4,o);sensorIncidentLog.observe(2,14,false,4,o);
 cloudWasActive=true;runSensorDiagnosticCloud();assert(cloudTransport.request.empty());cloudWasActive=false;
 runSensorDiagnosticCloud();assert(sensorCloudInFlight);std::string first=cloudTransport.request;
 cloudTransport.result=503;runSensorDiagnosticCloud();assert(!sensorCloudInFlight&&sensorCloudFailures==1&&!sensorCloudHadSuccess);
 clockMs+=60001;runSensorDiagnosticCloud();assert(sensorCloudInFlight);cloudTransport.result=204;runSensorDiagnosticCloud();assert(sensorCloudHadSuccess&&sensorCloudFailures==0);
 std::cout<<first;
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.cpp').write_text(code);subprocess.run(['clang++','-std=c++17','-I'+str(root/'firmware/Sketch_API_V1'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 raw=subprocess.check_output([str(p/'test')]);head,_,body=raw.partition(b'\r\n\r\n');data=json.loads(body)
 length=int([line for line in head.split(b'\r\n') if line.startswith(b'Content-Length:')][0].split(b':')[1]);assert length==len(body)
 assert data['p_report']['incidents'][0]['pin']=='D15' and data['p_report']['sensors'][0]['temperature'] is None
 assert data['p_report']['sensors'][1]['temperature']==24.5 and data['p_report']['sensors'][1]['fresh'] is True
 assert len(data['p_report']['incidents'])==1
print('Actual autonomous upload: valid bounded JSON, shared transport exclusion, failure retry and successful acknowledgment passed')
