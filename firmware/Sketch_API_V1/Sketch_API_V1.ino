#if !defined(ARDUINO_ESP8266_WEMOS_D1R1)
#error "This controller requires esp8266:esp8266:d1 (Wemos D1 R1)."
#endif
#include "HardwarePinPolicy.h"
#include "PinSelection.h"
#include "RelayTestPolicy.h"
#include "RelaySafetyPolicy.h"
#include "IncubatorStatePolicy.h"
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WiFiClientSecure.h>
#include <ESP8266mDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include "GrowDHT.h"
#include "SensorReadScheduler.h"
#include "SensorIncidentLog.h"
#include "SensorIncidentSync.h"
#include "JsonValidity.h"
#include <time.h>
#include <EEPROM.h>
#include <Schedule.h>
#include "EnvironmentalControl.h"
#include "SensorDisplayPolicy.h"
#include "CooperativeCloudTls.h"

// ======================================================
// GROWMANAGER — WEMOS D1 R1
// Functions + Auto / Manual
// ======================================================

const char* firmwareVersion = "2.6.25-diagnostic-cloud";
const char* deviceName = "armario-cultivo";

// ======================================================
// WIFI
// ======================================================

const char* ssid = "Irupe";
const char* password = "10203040";

// ======================================================
// EEPROM
// ======================================================

#define EEPROM_SIZE 1024
#define EEPROM_CLOUD 384
#define EEPROM_ENVIRONMENT 256
#define EEPROM_SENSOR_PROTECTION 512
#define EEPROM_SENSOR_DISPLAY 528
#define EEPROM_INCUBATOR_STATE 560
#define EEPROM_AC_OFF 576
#define EEPROM_AC_ON 580
#define EEPROM_AC_MAGIC 584
#define EEPROM_SECOND_DHT_MAGIC 600
#define EEPROM_SECOND_DHT_PIN 604
#define EEPROM_AC_SENSOR 608
#define EEPROM_AC_SENSOR_MAGIC 612
#define EEPROM_PIN_SELECTION 620
#define EEPROM_ENV_SENSOR 632
#define EEPROM_ENV_SENSOR_MAGIC 636
#define ENV_SENSOR_MAGIC 2630
int environmentSensor=1;
GrowPins::Selection pinSelection;
static_assert(EEPROM_PIN_SELECTION+sizeof(GrowPins::Selection)<=EEPROM_ENV_SENSOR,"Pin labels exceed EEPROM");
#define AC_SENSOR_MAGIC 2620
#define SECOND_DHT_MAGIC 2717
#define AC_MAGIC_VALUE 2613

// Hardware
#define EEPROM_HW_MAGIC       40
#define EEPROM_PIN_DHT        44
#define EEPROM_PIN_RELAY1     48
#define EEPROM_PIN_RELAY2     52
#define EEPROM_PIN_RELAY3     56
#define EEPROM_PIN_RELAY4     60

// Funciones
#define EEPROM_FN_MAGIC       64
#define EEPROM_RELAY1_FN      68
#define EEPROM_RELAY2_FN      69
#define EEPROM_RELAY3_FN      70
#define EEPROM_RELAY4_FN      71

// Modos
#define EEPROM_RELAY1_MODE    72
#define EEPROM_RELAY2_MODE    73
#define EEPROM_RELAY3_MODE    74
#define EEPROM_RELAY4_MODE    75

// Configuración cultivo
#define EEPROM_LIGHT_HOUR     80
#define EEPROM_LIGHT_MIN      84
#define EEPROM_LIGHT_DURATION 88

#define EEPROM_TEMP_MIN       92
#define EEPROM_TEMP_MAX       96

#define EEPROM_CONFIG_MAGIC   100
#define EEPROM_VENT_MODE      104
#define EEPROM_VENT_INTERVAL  108
#define EEPROM_VENT_DURATION  112
#define EEPROM_VENT_EMERGENCY 116
#define EEPROM_VENT_MAGIC     120
#define EEPROM_LIGHT_TRANSITION_MODE   124
#define EEPROM_LIGHT_TRANSITION_UNTIL  128
#define EEPROM_LIGHT_TRANSITION_MAGIC  132

#define HW_MAGIC_VALUE        2303
#define FN_MAGIC_VALUE        2404
#define CONFIG_MAGIC_VALUE    2405
#define VENT_MAGIC_VALUE      2501
#define LIGHT_TRANSITION_MAGIC_VALUE 2502
#define EEPROM_LIGHT_CHANNEL_MAGIC 140
#define EEPROM_LIGHT_CHANNELS 144
#define LIGHT_CHANNEL_MAGIC_VALUE 2701

// ======================================================
// HARDWARE
// ======================================================

int pinDHT = D5;

int relayPins[4] = {
  D4,
  D2,
  D6,
  D7
};

#define DHTTYPE DHT21
GrowDHT* dht = nullptr;
int pinDHTSala2 = D3;
GrowDHT* dhtSala2 = nullptr;

// ======================================================
// RELAY LOGIC
// ======================================================

// Active-low module, loads connected to COM + NO. HIGH releases the coil.
#define RELAY_ON LOW
#define RELAY_OFF HIGH

GrowRelay::Test relayTests[4];
GrowRelay::Safety relaySafety[4];
GrowRelay::SensorProtectionConfig sensorProtection;

bool relayStates[4] = {
  false,
  false,
  false,
  false
};

GrowRelay::IncubatorState incubatorState;

bool restartRequested = false;
unsigned long restartRequestedAt = 0;

// ======================================================
// FUNCIONES
// ======================================================

enum RelayFunction : byte {

  FN_NONE = 0,
  FN_LIGHT = 1,
  FN_VENTILATION = 2,
  FN_HEATER = 3,
  FN_PUMP = 4,
  FN_EXTRACTION = 5,
  FN_INTAKE = 6,
  FN_INCUBATOR = 7,
  FN_AC = 8
};

enum RelayMode : byte {

  MODE_MANUAL = 0,
  MODE_AUTO = 1
};

RelayFunction relayFunctions[4] = {

  FN_NONE,
  FN_NONE,
  FN_NONE,
  FN_NONE
};

RelayMode relayModes[4] = {

  MODE_MANUAL,
  MODE_MANUAL,
  MODE_MANUAL,
  MODE_MANUAL
};

// ======================================================
// CONFIGURACIÓN AUTOMÁTICA
// ======================================================

int lightStartHour = 18;
int lightStartMinute = 0;

int lightDurationHours = 12;
struct LightChannelConfig { int independent; int hour; int minute; int duration; };
LightChannelConfig lightChannels[4] = {{0,18,0,12},{0,18,0,12},{0,18,0,12},{0,18,0,12}};

enum LightTransitionMode : byte {
  LIGHT_TRANSITION_NONE,
  LIGHT_TRANSITION_HOLD_ON,
  LIGHT_TRANSITION_WAIT_START
};

LightTransitionMode lightTransitionMode = LIGHT_TRANSITION_NONE;
unsigned long lightTransitionUntil = 0;

float tempMin = 23.0;
float tempMax = 27.0;
float acOffTemperature = 24.0;
float acOnTemperature = 26.0;
int acSensor = 1;

// Ventilación configurable: intervalos, temperatura o ambas.

enum VentilationMode : byte {
  VENT_INTERVAL,
  VENT_TEMPERATURE,
  VENT_COMBINED
};

VentilationMode ventilationMode = VENT_COMBINED;

unsigned long ventilationInterval =
  10UL * 60UL * 1000UL;

unsigned long ventilationDuration =
  2UL * 60UL * 1000UL;

unsigned long ventilationEmergencyDuration =
  3UL * 60UL * 1000UL;

const unsigned long ventilationEmergencyCooldown =
  2UL * 60UL * 1000UL;

unsigned long lastVentilationCycle = 0;
unsigned long ventilationCycleStart = 0;

bool periodicVentilationActive = false;
bool emergencyVentilationActive = false;
unsigned long emergencyVentilationStart = 0;
unsigned long lastEmergencyVentilationEnd = 0;

// ======================================================
// DHT
// ======================================================

float temperature = 0;
float humidity = 0;
float latestTemperature = NAN, latestHumidity = NAN;
float latestTemperatureSala2 = NAN, latestHumiditySala2 = NAN;

bool dhtAvailable = false;
bool dhtReadingFresh = false;
bool dhtHasValidReading = false;

unsigned long lastDHTRead = 0;
unsigned long lastDHTSuccessAt = 0;
unsigned long dhtReadCount = 0;
unsigned long dhtSuccessCount = 0;
unsigned long dhtFailureCount = 0;
unsigned int dhtConsecutiveFailures = 0;
unsigned int dhtReinitializations = 0;
unsigned int dhtSala2Reinitializations = 0;
GrowSensors::Schedule sensorReadSchedule;
GrowSensors::IncidentLog sensorIncidentLog;
GrowSensors::IncidentSync sensorIncidentSync;
struct SensorJsonWriter { String* text=nullptr; void send(const char* value); };
struct SensorDiagnosticPairing {uint32_t magic;char workspace[37];char device[81];char token[65];};
SensorDiagnosticPairing sensorDiagnosticPairing={};
static constexpr int EEPROM_SENSOR_DIAGNOSTIC_PAIRING=640;
static_assert(EEPROM_SENSOR_DIAGNOSTIC_PAIRING+sizeof(SensorDiagnosticPairing)<=EEPROM_SIZE,"Diagnostic pairing exceeds EEPROM");
bool sensorCloudInFlight=false,sensorCloudBlocked=false,sensorCloudAttempted=false,sensorCloudHadSuccess=false;
uint32_t sensorCloudLastAttempt=0,sensorCloudLastSuccess=0,sensorCloudFailures=0;
int sensorCloudLastResult=0;

// Independent readings for Sala 2. Existing controls continue using Sala 1.
float temperatureSala2 = NAN, humiditySala2 = NAN;
bool dhtSala2Fresh = false, dhtSala2HasReading = false;
unsigned long dhtSala2LastSuccessAt = 0;
unsigned long dhtSala2ReadCount = 0, dhtSala2SuccessCount = 0;
unsigned long dhtSala2FailureCount = 0;
unsigned int dhtSala2ConsecutiveFailures = 0;

const unsigned long DHT_INTERVAL =
  5000;

const unsigned int DHT_FAILURE_THRESHOLD = 3;
const unsigned int DHT_REINITIALIZE_EVERY = 5;

// ======================================================
// WEB SERVER
// ======================================================

ESP8266WebServer server(80);

// ======================================================
// NTP
// ======================================================

bool timeSynced = false;

// ======================================================
// TIMERS
// ======================================================

unsigned long lastWiFiAttempt = 0;

extern char environmentRoomId[37];
const char* cloudHost = "rzkocbaztxasbnchgwwy.supabase.co";
const char* cloudPublishableKey = "sb_publishable_xnMIKJ72WwniGvsKuUJ0xQ_HKiX8M0K";
struct CloudPairing { uint32_t magic; char room[37]; char token[65]; };
CloudPairing cloudPairing={};
CooperativeCloudTls cloudTransport;
GrowCloud::Backlog cloudBacklog;
uint32_t cloudLastAttempt=0,cloudLastSuccess=0,cloudLastSample=0,cloudCapturedThrough=0,cloudEventAck=0,cloudEventCaptured=0;
unsigned cloudFailures=0;
struct CloudFault { uint32_t magic,reason,epc,step; } cloudFault={};
extern "C" void custom_crash_callback(struct rst_info* info,uint32_t,uint32_t){
 CloudFault record={0x47524631,info->reason,info->epc1,cloudTransport.lastStep};
 ESP.rtcUserMemoryWrite(0,reinterpret_cast<uint32_t*>(&record),sizeof(record));
}
bool cloudWorking=false,cloudSchedulerReady=false;
uint32_t environmentLastControlAt=0,environmentMaximumCloudGapMs=0;
bool cloudAttempted=false,cloudHadSuccess=false,cloudBlocked=false,cloudWasActive=false;
int cloudLastResult=0;
static_assert(EEPROM_CLOUD+sizeof(CloudPairing)<=EEPROM_SENSOR_PROTECTION,"Cloud EEPROM overflow");
static_assert(EEPROM_SENSOR_PROTECTION+sizeof(sensorProtection)<=EEPROM_SIZE,"Protection EEPROM overflow");
uint32_t cloudUtcEpoch() { time_t now=time(nullptr); return now>0?uint32_t(now):0; }
GrowSensors::Observation sensorObservation() {
 GrowSensors::Observation o;o.now=millis();o.epoch=cloudUtcEpoch();if(o.epoch<1700000000)o.epoch=0;
 o.heap=ESP.getFreeHeap();o.wifi=uint8_t(WiFi.status());o.rssi=WiFi.status()==WL_CONNECTED?WiFi.RSSI():0;
 for(unsigned i=0;i<4;i++)if(relayStates[i])o.relays|=1<<i;
 o.cloudActive=cloudTransport.active();o.cloudStep=cloudTransport.lastStep;return o;
}
void sensorDiagnosticEvent(uint8_t kind,uint8_t subject,int32_t value) {
 sensorIncidentLog.event(kind,subject,value,sensorObservation());
}
void observeDiagnosticWifi() {
 static int last=-1;const int current=int(WiFi.status());
 if(current!=last){last=current;sensorDiagnosticEvent(GrowSensors::WifiChanged,0,current);}
}
uint32_t roomEpoch() { uint32_t utc=cloudUtcEpoch();return utc>=1700000000?utc-10800UL:0; }
int roomHours() { return (roomEpoch()%86400UL)/3600; }
int roomMinutes() { return (roomEpoch()%3600UL)/60; }
void loadCloudPairing() {
  EEPROM.get(EEPROM_CLOUD,cloudPairing);cloudPairing.room[36]=0;cloudPairing.token[64]=0;
  if(cloudPairing.magic!=0x47524331||strlen(cloudPairing.room)!=36||strlen(cloudPairing.token)!=64){memset(&cloudPairing,0,sizeof(cloudPairing));return;}
  for(unsigned i=0;i<64;i++)if(!isxdigit(cloudPairing.token[i])){memset(&cloudPairing,0,sizeof(cloudPairing));return;}
}
void clearCloudPairing() {
  if(!sensorCloudInFlight)cloudTransport.cancel();cloudBacklog.clear();memset(&cloudFault,0,sizeof(cloudFault));ESP.rtcUserMemoryWrite(0,reinterpret_cast<uint32_t*>(&cloudFault),sizeof(cloudFault));memset(&cloudPairing,0,sizeof(cloudPairing));
  EEPROM.put(EEPROM_CLOUD,cloudPairing);EEPROM.commit();cloudAttempted=cloudHadSuccess=cloudWasActive=false;cloudBlocked=!cloudSchedulerReady;cloudFailures=0;cloudLastResult=cloudSchedulerReady?0:-10;cloudLastSample=0;cloudEventAck=cloudEventCaptured=0;
}
String cloudStatusJson() {
  bool paired=cloudPairing.magic==0x47524331;
  String state=!paired?"unconfigured":cloudBlocked?"blocked":WiFi.status()!=WL_CONNECTED?"offline":cloudUtcEpoch()<1700000000?"waiting_clock":cloudTransport.active()?"publishing":cloudLastResult>=200&&cloudLastResult<300?"connected":cloudFailures?"retrying":"ready";
  String json=F("{\"configured\":")+String(paired?"true":"false")+",\"state\":\""+state+"\",\"lastResult\":"+String(cloudLastResult)+",\"failures\":"+String(cloudFailures);
  json+=F(",\"lastSuccessAgeSeconds\":")+(cloudHadSuccess?String((millis()-cloudLastSuccess)/1000):String("null"));
  json+=F(",\"pendingReadings\":")+String(cloudBacklog.count)+",\"droppedReadings\":"+String(cloudBacklog.dropped)+",\"maximumStepMs\":"+String(cloudTransport.maximumStepMs)+",\"maximumControlGapMs\":"+String(environmentMaximumCloudGapMs)+",\"resetReason\":\""+ESP.getResetReason()+"\"}";
  json.remove(json.length()-1);
  json+=F(",\"tlsError\":")+String(cloudTransport.lastError)+",\"tlsStep\":"+String(cloudTransport.lastStep)+",\"crashReason\":"+String(cloudFault.magic==0x47524631?cloudFault.reason:0)+",\"crashStep\":"+String(cloudFault.magic==0x47524631?cloudFault.step:0)+",\"heap\":"+String(ESP.getFreeHeap())+"}";
  return json;
}
void handleCloudStatus() { addCORS();server.send(200,"application/json",cloudStatusJson()); }
void handleCloudPairing() {
  if(server.hasArg("enabled")&&server.arg("enabled")=="0"){clearCloudPairing();handleCloudStatus();return;}
  String room=server.arg("roomId"),token=server.arg("token");
  bool valid=room.length()==36&&room==String(environmentRoomId)&&token.length()==64;
  for(unsigned i=0;i<token.length();i++)if(!isxdigit(token[i]))valid=false;
  if(!valid){addCORS();server.send(400,"application/json","{\"error\":\"invalid_cloud_pairing\"}");return;}
  clearCloudPairing();cloudPairing.magic=0x47524331;room.toCharArray(cloudPairing.room,sizeof(cloudPairing.room));token.toCharArray(cloudPairing.token,sizeof(cloudPairing.token));
  EEPROM.put(EEPROM_CLOUD,cloudPairing);EEPROM.commit();handleCloudStatus();
}
String cloudReadingsJson() {
  String json=F("[");
  for(unsigned i=0;i<cloudBacklog.count&&i<8;i++){const auto& r=cloudBacklog.readings[i];if(i)json+=F(",");json+=F("{\"epoch\":")+String(r.epoch)+",\"temperature\":"+String(r.temperature,2)+",\"humidity\":"+String(r.humidity,2)+"}";}
  return json+"]";
}
void runCloudTelemetry() {
  if(sensorCloudInFlight)return;
  uint32_t now=millis();
  if(!cloudSchedulerReady||cloudPairing.magic!=0x47524331||String(cloudPairing.room)!=String(environmentRoomId))return;
  bool validClock=cloudUtcEpoch()>=1700000000;
  if(validClock&&environmentSensorFresh()&&GrowEnvironment::validReading(temperature,humidity)&&
    (cloudLastSample==0||GrowCloud::expired(now,cloudLastSample,GrowCloud::SampleInterval))){
    cloudLastSample=now;cloudBacklog.add(cloudUtcEpoch(),temperature,humidity);
  }
  if(cloudTransport.active()) { cloudWasActive=true;cloudWorking=true;cloudTransport.poll();cloudWorking=false; }
  if(cloudWasActive&&!cloudTransport.active()){
    cloudWasActive=false;cloudLastResult=cloudTransport.result;
    sensorDiagnosticEvent(GrowSensors::CloudFinished,0,cloudLastResult);
    if(cloudLastResult>=200&&cloudLastResult<300){cloudHadSuccess=true;cloudLastSuccess=now;cloudFailures=0;cloudBacklog.acknowledge(cloudCapturedThrough);cloudEventAck=cloudEventCaptured;}
    else {cloudFailures++;if((cloudLastResult>=400&&cloudLastResult<500&&cloudLastResult!=408&&cloudLastResult!=429)||cloudLastResult==-9)cloudBlocked=true;}
  }
  if(cloudTransport.active()||cloudBlocked||!validClock||WiFi.status()!=WL_CONNECTED)return;
  if(cloudAttempted&&!GrowCloud::expired(now,cloudLastAttempt,GrowCloud::retryDelay(cloudFailures)))return;
  cloudAttempted=true;cloudLastAttempt=now;
  String payload=buildStatusJson(8,true);
  if (!GrowJson::validObject(payload.c_str(),payload.length())) {cloudFailures++;cloudLastResult=-12;sensorDiagnosticEvent(GrowSensors::CloudFinished,0,-12);return;}
  payload.remove(payload.length()-1);payload+=",\"pendingReadings\":"+cloudReadingsJson()+"}";
  String body="{\"p_room_id\":\""+String(cloudPairing.room)+"\",\"p_token\":\""+String(cloudPairing.token)+"\",\"p_sampled_at\":"+String(cloudUtcEpoch())+",\"p_payload\":"+payload+"}";
  if (!GrowJson::validObject(body.c_str(),body.length())) {cloudFailures++;cloudLastResult=-12;sensorDiagnosticEvent(GrowSensors::CloudFinished,0,-12);return;}
  // Epoch seconds are accepted by a dedicated wrapper; no clock-formatting buffer needed.
  String request="POST /rest/v1/rpc/ingest_environment_device HTTP/1.1\r\nHost: "+String(cloudHost)+"\r\napikey: "+String(cloudPublishableKey)+"\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+String(body.length())+"\r\n\r\n"+body;
  cloudCapturedThrough=cloudBacklog.count?cloudBacklog.readings[(cloudBacklog.count<8?cloudBacklog.count:8)-1].sequence:0;
  if(cloudTransport.start(cloudHost,std::move(request),cloudUtcEpoch())) {cloudWasActive=true;sensorDiagnosticEvent(GrowSensors::CloudStarted,0,0);}
}

GrowEnvironment::Config environmentConfig;
GrowEnvironment::DisplayConfig sensorDisplay;
static_assert(EEPROM_SENSOR_PROTECTION+sizeof(sensorProtection)<=EEPROM_SENSOR_DISPLAY,"Protection EEPROM overlap");
static_assert(EEPROM_SENSOR_DISPLAY+sizeof(sensorDisplay)<=EEPROM_INCUBATOR_STATE,"Display EEPROM overlap");
static_assert(EEPROM_INCUBATOR_STATE+sizeof(incubatorState)<=EEPROM_AC_OFF,"AC EEPROM overlaps incubator state");
static_assert(EEPROM_AC_MAGIC+sizeof(int)<=EEPROM_SIZE,"AC EEPROM overflow");
GrowEnvironment::Controller environmentController;
char environmentRoomId[37] = "";
uint32_t environmentBootId = 0;
static_assert(EEPROM_ENVIRONMENT + sizeof(GrowEnvironment::Config) + 37 <= EEPROM_CLOUD, "EEPROM environment overflow");

bool environmentSensorFresh() {
  return dhtReadingFresh && dhtHasValidReading && millis()-lastDHTSuccessAt <= 15000UL;
}
// Supervised environmental control has its own explicitly selected sensor.
// Legacy heater/ventilation and AC keep their existing independent policies.
bool supervisedSensorFresh(int sensor) {
  if(sensor==2) return dhtSala2Fresh && dhtSala2HasReading && millis()-dhtSala2LastSuccessAt<=15000UL;
  return sensor==1 && environmentSensorFresh();
}
float supervisedTemperature(int sensor) { return sensor==2?temperatureSala2:temperature; }
float supervisedHumidity(int sensor) { return sensor==2?humiditySala2:humidity; }
uint32_t heaterSensorAgeMs() { return dhtHasValidReading ? uint32_t(millis()-lastDHTSuccessAt) : millis(); }
void saveEnvironmentConfig() {
  EEPROM.put(EEPROM_ENV_SENSOR,environmentSensor);
  int sensorMagic=ENV_SENSOR_MAGIC;EEPROM.put(EEPROM_ENV_SENSOR_MAGIC,sensorMagic);
  EEPROM.put(EEPROM_SENSOR_DISPLAY,sensorDisplay);
  EEPROM.put(EEPROM_SENSOR_PROTECTION,sensorProtection);
  EEPROM.put(EEPROM_ENVIRONMENT, environmentConfig);
  for (unsigned int i=0;i<sizeof(environmentRoomId);i++) EEPROM.write(EEPROM_ENVIRONMENT+sizeof(environmentConfig)+i, environmentRoomId[i]);
  EEPROM.commit();
}
void loadEnvironmentConfig() {
  int sensorMagic=0;EEPROM.get(EEPROM_ENV_SENSOR_MAGIC,sensorMagic);
  if(sensorMagic==ENV_SENSOR_MAGIC)EEPROM.get(EEPROM_ENV_SENSOR,environmentSensor);
  if(environmentSensor!=1&&environmentSensor!=2)environmentSensor=1;
  EEPROM.get(EEPROM_SENSOR_DISPLAY,sensorDisplay);
  if(!GrowEnvironment::validDisplayConfig(sensorDisplay))sensorDisplay=GrowEnvironment::DisplayConfig();
  EEPROM.get(EEPROM_SENSOR_PROTECTION,sensorProtection);
  if(!GrowRelay::validConfig(sensorProtection)) sensorProtection=GrowRelay::SensorProtectionConfig();
  EEPROM.get(EEPROM_ENVIRONMENT, environmentConfig);
  if (!GrowEnvironment::validConfig(environmentConfig)) { environmentConfig=GrowEnvironment::Config(); saveEnvironmentConfig(); }
  for (unsigned int i=0;i<sizeof(environmentRoomId);i++) environmentRoomId[i]=EEPROM.read(EEPROM_ENVIRONMENT+sizeof(environmentConfig)+i);
  environmentRoomId[36]=0;
  for(unsigned int i=0;i<strlen(environmentRoomId);i++) if(!isxdigit(environmentRoomId[i])&&environmentRoomId[i]!='-') {environmentRoomId[0]=0;environmentConfig.enabled=false;break;}
}
void runEnvironmentControl() {
  uint32_t now=millis();
  if(cloudWorking&&environmentLastControlAt&&now-environmentLastControlAt>environmentMaximumCloudGapMs)environmentMaximumCloudGapMs=now-environmentLastControlAt;
  environmentLastControlAt=now;
  GrowEnvironment::Channel channels[4];
  for(int i=0;i<4;i++) {
    GrowEnvironment::Role role=GrowEnvironment::None;
    if(relayFunctions[i]==FN_HEATER) role=GrowEnvironment::Heater;
    if(relayFunctions[i]==FN_VENTILATION) role=GrowEnvironment::Circulation;
    if(relayFunctions[i]==FN_EXTRACTION) role=GrowEnvironment::Extraction;
    if(relayFunctions[i]==FN_INTAKE) role=GrowEnvironment::Intake;
    channels[i]=GrowEnvironment::Channel(role,relayModes[i]==MODE_AUTO&&!relayTests[i].active,relayStates[i]);
  }
  uint8_t testing=0;for(int i=0;i<4;i++)if(relayTests[i].active)testing|=1<<i;
  uint8_t safetyMask=0;for(int i=0;i<4;i++)if(relaySafety[i].reason!=GrowRelay::Safety::Ready)safetyMask|=1<<i;
  for(int i=0;i<4;i++)if(safetyMask&(1<<i)){channels[i].automatic=false;channels[i].on=false;}
  environmentController.tick(millis(),environmentConfig,supervisedSensorFresh(environmentSensor),supervisedTemperature(environmentSensor),supervisedHumidity(environmentSensor),tempMin,tempMax,channels,testing,safetyMask);
  for(int i=0;i<4;i++)if(safetyMask&(1<<i))channels[i].on=false;
  for(int i=0;i<4;i++) if(channels[i].on!=relayStates[i]) setRelayState(i+1,channels[i].on);
}
String environmentJsonWithEvents(uint8_t eventLimit,bool recovering) {
  float value=GrowEnvironment::vpd(supervisedTemperature(environmentSensor),supervisedHumidity(environmentSensor));
  bool fresh=supervisedSensorFresh(environmentSensor)&&GrowEnvironment::validReading(supervisedTemperature(environmentSensor),supervisedHumidity(environmentSensor));
  String json;
  if (!json.reserve(1500 + eventLimit * 320)) return String();
  json=F("{\"enabled\":");
  json+=environmentConfig.enabled?"true":"false";
  json+=F(",\"sensorId\":");json+=environmentSensor;
  json+=F(",\"roomId\":\"")+String(environmentRoomId)+"\",\"bootId\":"+String(environmentBootId)+",\"uptimeMs\":"+String(millis());
  json+=F(",\"stage\":")+String(environmentConfig.stage)+",\"vpdMin\":"+String(environmentConfig.vpdMin,2)+",\"vpdMax\":"+String(environmentConfig.vpdMax,2);
  json+=F(",\"vpd\":")+(fresh?String(value,3):String("null"));
  json+=F(",\"state\":\"")+String(!fresh?"unknown":value<environmentConfig.vpdMin?"low":value>environmentConfig.vpdMax?"high":"optimal")+"\"";
  json+=F(",\"criticalHot\":")+String(environmentConfig.criticalHot,1)+",\"criticalCold\":"+String(environmentConfig.criticalCold,1)+",\"criticalHumidity\":"+String(environmentConfig.criticalHumidity,1);
  json+=F(",\"minimumSwitchSeconds\":")+String(environmentConfig.minimumSwitchMs/1000)+",\"responseSeconds\":"+String(environmentConfig.responseWindowMs/1000)+",\"responseDelta\":"+String(environmentConfig.responseDelta,1);
  json+=F(",\"tempMin\":")+String(tempMin,1)+",\"tempMax\":"+String(tempMax,1);
  json+=F(",\"humidityMin\":")+String(sensorDisplay.humidityMin,1)+",\"humidityMax\":"+String(sensorDisplay.humidityMax,1);
  json+=F(",\"humidityResponseDelta\":")+String(environmentConfig.humidityResponseDelta,1);
  json+=F(",\"exchangeOnSensorFailure\":")+String(environmentConfig.exchangeOnSensorFailure?"true":"false");
  json+=F(",\"safety\":[");for(int i=0;i<4;i++){if(i)json+=",";json+=String((int)relaySafety[i].reason);}json+="]";
  json+=F(",\"heaterSensorProtectionEnabled\":")+String(sensorProtection.enabled?"true":"false");
  json+=F(",\"heaterSensorTimeoutSeconds\":")+String(sensorProtection.timeoutSeconds);
  json+=F(",\"heaterSensorAgeSeconds\":")+String(heaterSensorAgeMs()/1000);
  json+=F(",\"cloud\":")+cloudStatusJson();
  json+=F(",\"alarms\":")+String(environmentController.alarms)+F(",\"failedOutputs\":")+String(environmentController.failedOutputs())+",\"sequence\":"+String(environmentController.sequence)+",\"events\":[";
  uint8_t count=environmentController.count<eventLimit?environmentController.count:eventLimit;
  uint32_t first=environmentController.sequence-count+1;
  if(recovering){
    uint32_t oldest=environmentController.sequence-environmentController.count+1;
    first=cloudEventAck+1>oldest?cloudEventAck+1:oldest;
    uint32_t pending=environmentController.sequence>=first?environmentController.sequence-first+1:0;
    count=pending<eventLimit?pending:eventLimit;cloudEventCaptured=count?first+count-1:cloudEventAck;
  }
  for(unsigned int i=0;i<count;i++) {
    const auto& event=environmentController.events[(first+i-1)%GrowEnvironment::Controller::EventCapacity];
    if(i) json+=F(",");
    json+=F("{\"sequence\":")+String(event.sequence)+",\"uptimeMs\":"+String(event.at)+",\"alarms\":"+String(event.alarms)+",\"outputs\":"+String(event.outputs);
    json+=F(",\"temperature\":")+(isfinite(event.temperature)?String(event.temperature,2):String("null"));
    json+=F(",\"humidity\":")+(isfinite(event.humidity)?String(event.humidity,2):String("null"));
    json+=F(",\"vpdMin\":")+String(event.minimum,2)+F(",\"vpdMax\":")+String(event.maximum,2);
    json+=F(",\"automatic\":")+String(event.automatic)+F(",\"testing\":")+String(event.testing)+F(",\"state\":")+String(event.state)+F(",\"roles\":")+String(event.roles)+F(",\"enabled\":")+String(event.enabled?"true":"false")+"}";
  }
  return json+"]}";
}
String environmentJson() { return environmentJsonWithEvents(16,false); }
void handleEnvironment() { addCORS(); server.send(200,"application/json",environmentJson()); }
void handleSetEnvironment() {
  int nextSensor=environmentSensor;
  if(server.hasArg("sensorId")) {
    String value=server.arg("sensorId");
    if(value!="1"&&value!="2") {addCORS();server.send(400,"application/json","{\"error\":\"invalid_environment_sensor\"}");return;}
    nextSensor=value.toInt();
  }
  GrowEnvironment::Config next=environmentConfig;
  GrowEnvironment::DisplayConfig nextDisplay=sensorDisplay;
  const char* displayFields[]={"humidityMin","humidityMax"};
  for(int i=0;i<2;i++)if(server.hasArg(displayFields[i])){
    String raw=server.arg(displayFields[i]);char* end=nullptr;float number=strtof(raw.c_str(),&end);
    if(!raw.length()||end==raw.c_str()||*end||!isfinite(number)){addCORS();server.send(400,"application/json","{\"error\":\"invalid_humidity_target\"}");return;}
    if(i==0)nextDisplay.humidityMin=number;else nextDisplay.humidityMax=number;
  }
  if(!GrowEnvironment::validDisplayConfig(nextDisplay)){addCORS();server.send(400,"application/json","{\"error\":\"invalid_humidity_target\"}");return;}

  GrowRelay::SensorProtectionConfig nextProtection=sensorProtection;
  if(server.hasArg("heaterSensorProtectionEnabled")) {
    String enabled=server.arg("heaterSensorProtectionEnabled");
    if(enabled!="0"&&enabled!="1"){addCORS();server.send(400,"application/json","{\"error\":\"invalid_sensor_protection\"}");return;}
    nextProtection.enabled=enabled=="1";
  }
  if(server.hasArg("heaterSensorTimeoutSeconds")) {
    String raw=server.arg("heaterSensorTimeoutSeconds");char* end=nullptr;float seconds=strtof(raw.c_str(),&end);
    if(raw.length()==0||end==raw.c_str()||*end!=0||!isfinite(seconds)||floorf(seconds)!=seconds||seconds<60||seconds>3600){addCORS();server.send(400,"application/json","{\"error\":\"invalid_sensor_protection\"}");return;}
    nextProtection.timeoutSeconds=(uint32_t)seconds;
  }
  const char* numericFields[]={"stage","vpdMin","vpdMax","criticalHot","criticalCold","criticalHumidity","minimumSwitchSeconds","responseSeconds","responseDelta","humidityResponseDelta"};
  for(unsigned int i=0;i<sizeof(numericFields)/sizeof(numericFields[0]);i++) if(server.hasArg(numericFields[i])) {
    String raw=server.arg(numericFields[i]); char* end=nullptr; float number=strtof(raw.c_str(),&end);
    bool integerField=i==0||i==6||i==7;
    if(raw.length()==0||end==raw.c_str()||*end!=0||!isfinite(number)||(integerField&&floorf(number)!=number)||(i==0&&(number<0||number>3))||(i==6&&(number<5||number>300))||(i==7&&(number<60||number>1800))) {
      addCORS(); server.send(400,"application/json","{\"error\":\"invalid_environment_config\"}"); return;
    }
  }
  if(server.hasArg("exchangeOnSensorFailure")&&server.arg("exchangeOnSensorFailure")!="0"&&server.arg("exchangeOnSensorFailure")!="1") {
    addCORS(); server.send(400,"application/json","{\"error\":\"invalid_environment_config\"}"); return;
  }

  if(server.hasArg("enabled")) { if(server.arg("enabled")!="0"&&server.arg("enabled")!="1") { addCORS(); server.send(400,"application/json","{\"error\":\"invalid_environment_config\"}"); return; } next.enabled=server.arg("enabled")=="1"; }
  if(server.hasArg("stage")) next.stage=server.arg("stage").toInt();
  if(server.hasArg("vpdMin")) next.vpdMin=server.arg("vpdMin").toFloat();
  if(server.hasArg("vpdMax")) next.vpdMax=server.arg("vpdMax").toFloat();
  if(server.hasArg("criticalHot")) next.criticalHot=server.arg("criticalHot").toFloat();
  if(server.hasArg("criticalCold")) next.criticalCold=server.arg("criticalCold").toFloat();
  if(server.hasArg("criticalHumidity")) next.criticalHumidity=server.arg("criticalHumidity").toFloat();
  if(server.hasArg("minimumSwitchSeconds")) next.minimumSwitchMs=server.arg("minimumSwitchSeconds").toInt()*1000UL;
  if(server.hasArg("responseSeconds")) next.responseWindowMs=server.arg("responseSeconds").toInt()*1000UL;
  if(server.hasArg("responseDelta")) next.responseDelta=server.arg("responseDelta").toFloat();
  if(server.hasArg("exchangeOnSensorFailure")) next.exchangeOnSensorFailure=server.arg("exchangeOnSensorFailure")=="1";
  if(server.hasArg("humidityResponseDelta")) next.humidityResponseDelta=server.arg("humidityResponseDelta").toFloat();
  String room=server.hasArg("roomId")?server.arg("roomId"):String(environmentRoomId);
  room.toLowerCase();
  bool roomValid=room.length()==36;
  for(unsigned int i=0;i<room.length();i++) if((i==8||i==13||i==18||i==23)?room[i]!='-':!isxdigit(room[i])) roomValid=false;
  if(!GrowEnvironment::validConfig(next)||(next.enabled&&!roomValid)||next.criticalCold>=tempMin||next.criticalHot<=tempMax) {
    addCORS(); server.send(400,"application/json","{\"error\":\"invalid_environment_config\"}"); return;
  }
  if(next.enabled&&(!environmentConfig.enabled||nextSensor!=environmentSensor)&&(!supervisedSensorFresh(nextSensor)||!GrowEnvironment::validReading(supervisedTemperature(nextSensor),supervisedHumidity(nextSensor)))) {
    addCORS(); server.send(409,"application/json","{\"error\":\"environment_sensor_unavailable\"}"); return;
  }
  if(room!=String(environmentRoomId)) clearCloudPairing();
  sensorDisplay=nextDisplay;
  sensorProtection=nextProtection;
  for(int i=0;i<4;i++)setRelayState(i+1,relayStates[i]);
  environmentSensor=nextSensor;
  environmentConfig=next; room.toCharArray(environmentRoomId,sizeof(environmentRoomId)); saveEnvironmentConfig();
  runEnvironmentControl(); handleEnvironment();
}
void handleRelayTest() {
  int id=server.arg("id").toInt();String state=server.arg("state");
  if(id<1||id>4||(state!="on"&&state!="off"&&state!="cancel")){addCORS();server.send(400,"application/json","{\"error\":\"invalid_test\"}");return;}
  int i=id-1;int seconds=server.hasArg("seconds")?server.arg("seconds").toInt():0;
  if(seconds<0||seconds>30){addCORS();server.send(400,"application/json","{\"error\":\"invalid_test_duration\"}");return;}
  if(state=="cancel"){if(relayTests[i].active)setRelayState(id,relayTests[i].stop());runAutomations();addCORS();server.send(200,"application/json","{\"ok\":true}");return;}
  bool on=state=="on";
  if(!on&&environmentConfig.enabled&&(relayFunctions[i]==FN_EXTRACTION||relayFunctions[i]==FN_INTAKE)&&(supervisedTemperature(environmentSensor)>=environmentConfig.criticalHot||(!supervisedSensorFresh(environmentSensor)&&environmentConfig.exchangeOnSensorFailure))){addCORS();server.send(409,"application/json","{\"error\":\"environment_protection_active\"}");return;}
  bool previous=relayStates[i];if(!setRelayState(id,on)){addCORS();server.send(409,"application/json","{\"error\":\"safety_lock_requires_review\"}");return;}relayTests[i].begin(millis(),on,previous,seconds);runEnvironmentControl();
  addCORS();server.send(200,"application/json","{\"ok\":true,\"seconds\":"+String(seconds)+"}");
}
void handleAcknowledgeEnvironment() {
  if(!environmentSensorFresh()||!GrowEnvironment::validReading(temperature,humidity)){addCORS();server.send(409,"application/json","{\"error\":\"unsafe_to_rearm\"}");return;}
  environmentController.acknowledge();
  for(int i=0;i<4;i++)relaySafety[i].acknowledge(true);
  runEnvironmentControl();handleEnvironment();
}

// ======================================================
// PIN UTILITIES
// ======================================================

bool digitalPinAllowed(int pin) { return GrowPins::allowed(pin); }
String pinToString(int pin) {
  const int assigned[]={pinDHT,pinDHTSala2,relayPins[0],relayPins[1],relayPins[2],relayPins[3]};
  for(unsigned i=0;i<6;i++) if(assigned[i]==pin) return String(pinSelection.label(i,pin));
  return String(GrowPins::name(pin));
}
int stringToPin(String value) { value.toUpperCase(); return GrowPins::parse(value.c_str()); }

// ======================================================
// FUNCTION UTILITIES
// ======================================================

String functionToString(RelayFunction fn) {

  switch (fn) {

    case FN_LIGHT:
      return "light";

    case FN_VENTILATION:
      return "ventilation";

    case FN_HEATER:
      return "heater";

    case FN_PUMP:
      return "pump";
    case FN_EXTRACTION: return "extraction";
    case FN_INTAKE: return "intake";
    case FN_AC: return "ac";
    case FN_INCUBATOR: return "incubator";

    default:
      return "none";
  }
}

// ======================================================

RelayFunction stringToFunction(String value) {

  value.toLowerCase();

  if (value == "light")
    return FN_LIGHT;

  if (value == "ventilation")
    return FN_VENTILATION;

  if (value == "heater")
    return FN_HEATER;

  if (value == "extraction") return FN_EXTRACTION;
  if (value == "intake") return FN_INTAKE;
  if (value == "ac") return FN_AC;
  if (value == "incubator") return FN_INCUBATOR;

  if (value == "pump")
    return FN_PUMP;

  return FN_NONE;
}

// ======================================================

String modeToString(RelayMode mode) {

  if (mode == MODE_AUTO)
    return "auto";

  return "manual";
}

// ======================================================

RelayMode stringToMode(String value) {

  value.toLowerCase();

  if (value == "auto")
    return MODE_AUTO;

  return MODE_MANUAL;
}

// ======================================================
// HARDWARE VALIDATION
// ======================================================

bool pinConfigurationValid(
  int dhtPin,
  int r1,
  int r2,
  int r3,
  int r4,
  int secondDHT = -1
) {

  int pins[6] = {

    dhtPin,
    r1,
    r2,
    r3,
    r4,
    secondDHT < 0 ? pinDHTSala2 : secondDHT
  };

  for (int i = 0; i < 6; i++) {

    if (!digitalPinAllowed(pins[i]))
      return false;
  }

  for (int i = 0; i < 6; i++) {

    for (int j = i + 1; j < 6; j++) {

      if (pins[i] == pins[j])
        return false;
    }
  }

  return true;
}

// ======================================================
// EEPROM HARDWARE
// ======================================================

void saveHardwareConfig() {
  pinSelection=GrowPins::Selection();
  EEPROM.put(EEPROM_PIN_SELECTION,pinSelection);
  int secondMagic=SECOND_DHT_MAGIC;
  EEPROM.put(EEPROM_SECOND_DHT_MAGIC,secondMagic);
  EEPROM.put(EEPROM_SECOND_DHT_PIN,pinDHTSala2);

  EEPROM.put(
    EEPROM_PIN_DHT,
    pinDHT
  );

  EEPROM.put(
    EEPROM_PIN_RELAY1,
    relayPins[0]
  );

  EEPROM.put(
    EEPROM_PIN_RELAY2,
    relayPins[1]
  );

  EEPROM.put(
    EEPROM_PIN_RELAY3,
    relayPins[2]
  );

  EEPROM.put(
    EEPROM_PIN_RELAY4,
    relayPins[3]
  );

  int magic =
    HW_MAGIC_VALUE;

  EEPROM.put(
    EEPROM_HW_MAGIC,
    magic
  );

  EEPROM.commit();
}

// ======================================================

void loadHardwareConfig() {
  EEPROM.get(EEPROM_PIN_SELECTION,pinSelection);
  int secondMagic=0; EEPROM.get(EEPROM_SECOND_DHT_MAGIC,secondMagic);
  if(secondMagic==SECOND_DHT_MAGIC)EEPROM.get(EEPROM_SECOND_DHT_PIN,pinDHTSala2);
  if(!digitalPinAllowed(pinDHTSala2))pinDHTSala2=D3;

  int magic = 0;

  EEPROM.get(
    EEPROM_HW_MAGIC,
    magic
  );

  if (magic != HW_MAGIC_VALUE) {

    pinDHT = D5;
    pinDHTSala2 = D3;

    relayPins[0] = D4;
    relayPins[1] = D2;
    relayPins[2] = D6;
    relayPins[3] = D7;

    saveHardwareConfig();

    return;
  }

  EEPROM.get(
    EEPROM_PIN_DHT,
    pinDHT
  );

  EEPROM.get(
    EEPROM_PIN_RELAY1,
    relayPins[0]
  );

  EEPROM.get(
    EEPROM_PIN_RELAY2,
    relayPins[1]
  );

  EEPROM.get(
    EEPROM_PIN_RELAY3,
    relayPins[2]
  );

  EEPROM.get(
    EEPROM_PIN_RELAY4,
    relayPins[3]
  );

  if (
    !pinConfigurationValid(
      pinDHT,
      relayPins[0],
      relayPins[1],
      relayPins[2],
      relayPins[3]
    )
  ) {

    pinDHT = D5;
    pinDHTSala2 = D3;

    relayPins[0] = D4;
    relayPins[1] = D2;
    relayPins[2] = D6;
    relayPins[3] = D7;

    saveHardwareConfig();
  }
}

// Persist only explicit incubator commands, never automatic outputs or tests.
void saveIncubatorState() {
  EEPROM.put(EEPROM_INCUBATOR_STATE,incubatorState);
  EEPROM.commit();
}
void loadIncubatorState() {
  EEPROM.get(EEPROM_INCUBATOR_STATE,incubatorState);
  if(!incubatorState.valid())incubatorState=GrowRelay::IncubatorState();
}
void rememberIncubatorState(int index,bool on) {
  if(incubatorState.set(index,on))saveIncubatorState();
}

// ======================================================
// EEPROM FUNCTIONS
// ======================================================

void saveFunctionConfig() {

  for (int i = 0; i < 4; i++) {

    EEPROM.write(
      EEPROM_RELAY1_FN + i,
      (byte) relayFunctions[i]
    );

    EEPROM.write(
      EEPROM_RELAY1_MODE + i,
      (byte) relayModes[i]
    );
  }

  int magic =
    FN_MAGIC_VALUE;

  EEPROM.put(
    EEPROM_FN_MAGIC,
    magic
  );

  EEPROM.commit();
}

// ======================================================

void loadFunctionConfig() {

  int magic = 0;

  EEPROM.get(
    EEPROM_FN_MAGIC,
    magic
  );

  if (magic != FN_MAGIC_VALUE) {

    for (int i = 0; i < 4; i++) {

      relayFunctions[i] =
        FN_NONE;

      relayModes[i] =
        MODE_MANUAL;
    }

    saveFunctionConfig();

    return;
  }

  for (int i = 0; i < 4; i++) {

    byte fn =
      EEPROM.read(
        EEPROM_RELAY1_FN + i
      );

    byte mode =
      EEPROM.read(
        EEPROM_RELAY1_MODE + i
      );

    if (fn > FN_AC)
      fn = FN_NONE;

    if (mode > MODE_AUTO || fn == FN_INCUBATOR)
      mode = MODE_MANUAL;

    relayFunctions[i] =
      (RelayFunction) fn;

    relayModes[i] =
      (RelayMode) mode;
  }
}

// ======================================================
// EEPROM CONFIG
// ======================================================

void saveControlConfig() {
  EEPROM.put(EEPROM_AC_SENSOR,acSensor);
  int sensorMagic=AC_SENSOR_MAGIC;EEPROM.put(EEPROM_AC_SENSOR_MAGIC,sensorMagic);
  EEPROM.put(EEPROM_AC_OFF, acOffTemperature);
  EEPROM.put(EEPROM_AC_ON, acOnTemperature);
  int acMagic = AC_MAGIC_VALUE;
  EEPROM.put(EEPROM_AC_MAGIC, acMagic);


  EEPROM.put(
    EEPROM_LIGHT_HOUR,
    lightStartHour
  );

  EEPROM.put(
    EEPROM_LIGHT_MIN,
    lightStartMinute
  );

  EEPROM.put(
    EEPROM_LIGHT_DURATION,
    lightDurationHours
  );

  EEPROM.put(
    EEPROM_TEMP_MIN,
    tempMin
  );

  EEPROM.put(
    EEPROM_TEMP_MAX,
    tempMax
  );

  byte savedVentilationMode = (byte) ventilationMode;
  unsigned int savedVentilationInterval = ventilationInterval / 60000UL;
  unsigned int savedVentilationDuration = ventilationDuration / 60000UL;
  unsigned int savedEmergencyDuration = ventilationEmergencyDuration / 60000UL;

  EEPROM.put(EEPROM_VENT_MODE, savedVentilationMode);
  EEPROM.put(EEPROM_VENT_INTERVAL, savedVentilationInterval);
  EEPROM.put(EEPROM_VENT_DURATION, savedVentilationDuration);
  EEPROM.put(EEPROM_VENT_EMERGENCY, savedEmergencyDuration);

  int ventMagic = VENT_MAGIC_VALUE;
  EEPROM.put(EEPROM_VENT_MAGIC, ventMagic);

  byte savedLightTransitionMode = (byte) lightTransitionMode;
  EEPROM.put(EEPROM_LIGHT_TRANSITION_MODE, savedLightTransitionMode);
  EEPROM.put(EEPROM_LIGHT_TRANSITION_UNTIL, lightTransitionUntil);
  int lightTransitionMagic = LIGHT_TRANSITION_MAGIC_VALUE;
  EEPROM.put(EEPROM_LIGHT_TRANSITION_MAGIC, lightTransitionMagic);

  int magic =
    CONFIG_MAGIC_VALUE;

  EEPROM.put(
    EEPROM_CONFIG_MAGIC,
    magic
  );

  EEPROM.commit();
}

// ======================================================

void loadControlConfig() {
  int sensorMagic=0;EEPROM.get(EEPROM_AC_SENSOR_MAGIC,sensorMagic);
  if(sensorMagic==AC_SENSOR_MAGIC)EEPROM.get(EEPROM_AC_SENSOR,acSensor);
  if(acSensor!=1&&acSensor!=2)acSensor=1;
  int acMagic = 0;
  EEPROM.get(EEPROM_AC_MAGIC, acMagic);
  if (acMagic == AC_MAGIC_VALUE) {
    EEPROM.get(EEPROM_AC_OFF, acOffTemperature);
    EEPROM.get(EEPROM_AC_ON, acOnTemperature);
    if (!isfinite(acOffTemperature) || !isfinite(acOnTemperature) ||
        acOffTemperature < 0 || acOnTemperature > 50 || acOffTemperature >= acOnTemperature) {
      acOffTemperature = 24.0;
      acOnTemperature = 26.0;
    }
  }


  int magic = 0;

  EEPROM.get(
    EEPROM_CONFIG_MAGIC,
    magic
  );

  if (magic != CONFIG_MAGIC_VALUE) {

    lightStartHour = 18;
    lightStartMinute = 0;
    lightDurationHours = 12;

    tempMin = 23;
    tempMax = 27;

    saveControlConfig();

    return;
  }

  EEPROM.get(
    EEPROM_LIGHT_HOUR,
    lightStartHour
  );

  EEPROM.get(
    EEPROM_LIGHT_MIN,
    lightStartMinute
  );

  EEPROM.get(
    EEPROM_LIGHT_DURATION,
    lightDurationHours
  );

  EEPROM.get(
    EEPROM_TEMP_MIN,
    tempMin
  );

  EEPROM.get(
    EEPROM_TEMP_MAX,
    tempMax
  );

  int ventMagic = 0;
  EEPROM.get(EEPROM_VENT_MAGIC, ventMagic);

  if (ventMagic == VENT_MAGIC_VALUE) {
    byte savedVentilationMode = VENT_COMBINED;
    unsigned int savedVentilationInterval = 10;
    unsigned int savedVentilationDuration = 2;
    unsigned int savedEmergencyDuration = 3;
    EEPROM.get(EEPROM_VENT_MODE, savedVentilationMode);
    EEPROM.get(EEPROM_VENT_INTERVAL, savedVentilationInterval);
    EEPROM.get(EEPROM_VENT_DURATION, savedVentilationDuration);
    EEPROM.get(EEPROM_VENT_EMERGENCY, savedEmergencyDuration);
    ventilationMode = savedVentilationMode <= VENT_COMBINED ? (VentilationMode) savedVentilationMode : VENT_COMBINED;
    if (savedVentilationInterval < 1 || savedVentilationInterval > 1440) savedVentilationInterval = 10;
    if (savedVentilationDuration < 1 || savedVentilationDuration > 60 || savedVentilationDuration >= savedVentilationInterval) savedVentilationDuration = 2;
    if (savedEmergencyDuration < 1 || savedEmergencyDuration > 10) savedEmergencyDuration = 3;
    ventilationInterval = (unsigned long) savedVentilationInterval * 60000UL;
    ventilationDuration = (unsigned long) savedVentilationDuration * 60000UL;
    ventilationEmergencyDuration = (unsigned long) savedEmergencyDuration * 60000UL;
  } else {
    ventilationMode = VENT_COMBINED;
    ventilationInterval = 10UL * 60000UL;
    ventilationDuration = 2UL * 60000UL;
    ventilationEmergencyDuration = 3UL * 60000UL;
    saveControlConfig();
  }

  int lightTransitionMagic = 0;
  EEPROM.get(EEPROM_LIGHT_TRANSITION_MAGIC, lightTransitionMagic);
  if (lightTransitionMagic == LIGHT_TRANSITION_MAGIC_VALUE) {
    byte savedLightTransitionMode = LIGHT_TRANSITION_NONE;
    EEPROM.get(EEPROM_LIGHT_TRANSITION_MODE, savedLightTransitionMode);
    EEPROM.get(EEPROM_LIGHT_TRANSITION_UNTIL, lightTransitionUntil);
    lightTransitionMode = savedLightTransitionMode <= LIGHT_TRANSITION_WAIT_START
      ? (LightTransitionMode) savedLightTransitionMode
      : LIGHT_TRANSITION_NONE;
  } else {
    lightTransitionMode = LIGHT_TRANSITION_NONE;
    lightTransitionUntil = 0;
    saveControlConfig();
  }

  if (
    lightStartHour < 0 ||
    lightStartHour > 23
  )
    lightStartHour = 18;

  if (
    lightStartMinute < 0 ||
    lightStartMinute > 59
  )
    lightStartMinute = 0;

  if (
    lightDurationHours < 1 ||
    lightDurationHours > 24
  )
    lightDurationHours = 12;

  if (
    tempMin < 0 ||
    tempMin > 50
  )
    tempMin = 23;

  if (
    tempMax < 0 ||
    tempMax > 50
  )
    tempMax = 27;

  if (tempMax <= tempMin)
    tempMax = tempMin + 2;
}

// ======================================================
// INITIALIZE HARDWARE
// ======================================================

void initializeHardware() {

  for (int i = 0; i < 4; i++) {

    // Seguridad al iniciar

    digitalWrite(
      relayPins[i],
      RELAY_OFF
    );

    pinMode(relayPins[i], OUTPUT);
    relayStates[i] = false;
    relaySafety[i].reset();

  }

  if (dht != nullptr) {

    delete dht;
    dht = nullptr;
  }

  dht =
    new GrowDHT(
      pinDHT,
      DHTTYPE
    );

  dht->begin();
  if(dhtSala2 != nullptr)delete dhtSala2;
  dhtSala2 = new GrowDHT(pinDHTSala2,DHTTYPE);
  dhtSala2->begin();
  sensorReadSchedule.begin(millis());
}

// ======================================================
// RELAY CONTROL
// ======================================================

bool setRelayState(
  int relayNumber,
  bool state
) {

  if (
    relayNumber < 1 ||
    relayNumber > 4
  )
    return false;

  int index =
    relayNumber - 1;

  bool accepted=relaySafety[index].request(state,relayFunctions[index]==FN_HEATER,
    sensorProtection.enabled,heaterSensorAgeMs(),sensorProtection.timeoutSeconds*1000UL);
  bool requested=state;
  state=accepted;
  digitalWrite(
    relayPins[index],
    state
      ? RELAY_ON
      : RELAY_OFF
  );

  bool changed=relayStates[index]!=state;
  relayStates[index] =
    state;
  if(changed)sensorDiagnosticEvent(GrowSensors::RelayChanged,relayNumber,state?1:0);

  return state==requested;
}

// ======================================================
// FIND FUNCTION
// ======================================================

int findRelayByFunction(
  RelayFunction fn
) {

  for (int i = 0; i < 4; i++) {

    if (
      relayFunctions[i] == fn
    )
      return i;
  }

  return -1;
}

// ======================================================
// LIGHT SCHEDULE
// ======================================================

bool lightShouldBeOn() {

  if (!timeSynced)
    return false;

  int current =
    roomHours() * 60 +
    roomMinutes();

  int start =
    lightStartHour * 60 +
    lightStartMinute;

  int end =
    (
      start +
      lightDurationHours * 60
    ) % 1440;

  if (lightDurationHours == 24) return true;
  if (start == end)
    return false;

  if (start < end) {

    return (
      current >= start &&
      current < end
    );
  }

  return (
    current >= start ||
    current < end
  );
}

// ======================================================
// AUTOMATIC LIGHT
// ======================================================

void loadLightChannels() {
  int magic=0; EEPROM.get(EEPROM_LIGHT_CHANNEL_MAGIC,magic);
  if(magic!=LIGHT_CHANNEL_MAGIC_VALUE) return;
  for(int i=0;i<4;i++) {
    LightChannelConfig value; EEPROM.get(EEPROM_LIGHT_CHANNELS+i*16,value);
    if((value.independent==0||value.independent==1)&&value.hour>=0&&value.hour<24&&value.minute>=0&&value.minute<60&&value.duration>=1&&value.duration<=24) lightChannels[i]=value;
  }
}
void saveLightChannels() {
  int magic=LIGHT_CHANNEL_MAGIC_VALUE; EEPROM.put(EEPROM_LIGHT_CHANNEL_MAGIC,magic);
  for(int i=0;i<4;i++) EEPROM.put(EEPROM_LIGHT_CHANNELS+i*16,lightChannels[i]);
  EEPROM.commit();
}
bool channelLightShouldBeOn(int i) {
  if(!lightChannels[i].independent) return lightShouldBeOn();
  if(!timeSynced) return false;
  if(lightChannels[i].duration==24) return true;
  int now=roomHours()*60+roomMinutes();
  int start=lightChannels[i].hour*60+lightChannels[i].minute;
  int end=(start+lightChannels[i].duration*60)%1440;
  return start<end ? now>=start&&now<end : now>=start||now<end;
}
void automaticLightControl() {
  if(!timeSynced){for(int i=0;i<4;i++)if(relayFunctions[i]==FN_LIGHT&&relayModes[i]==MODE_AUTO&&!relayTests[i].active)setRelayState(i+1,false);return;}
  if(lightTransitionMode!=LIGHT_TRANSITION_NONE&&lightTransitionUntil<=roomEpoch()) {
    lightTransitionMode=LIGHT_TRANSITION_NONE;lightTransitionUntil=0;saveControlConfig();
  }
  for(int i=0;i<4;i++) {
    if(relayFunctions[i]!=FN_LIGHT||relayModes[i]!=MODE_AUTO||relayTests[i].active) continue;
    bool on=channelLightShouldBeOn(i);
    if(!lightChannels[i].independent&&lightTransitionMode!=LIGHT_TRANSITION_NONE) on=lightTransitionMode==LIGHT_TRANSITION_HOLD_ON;
    setRelayState(i+1,on);
  }
}

// ======================================================
// AUTOMATIC HEATER
// ======================================================

void automaticHeaterControl() {

  int relay =
    findRelayByFunction(
      FN_HEATER
    );

  if (relay < 0)
    return;

  if (
    relayModes[relay] !=
    MODE_AUTO
  )
    return;

  if(relayTests[relay].active)return;
  if (!environmentSensorFresh()) return; // Keep previous command during the configured grace period.

  if (
    temperature < tempMin
  ) {

    setRelayState(
      relay + 1,
      true
    );
  }

  else if (
    temperature >= tempMin + 1
  ) {

    setRelayState(
      relay + 1,
      false
    );
  }
}

// ======================================================
// AUTOMATIC VENTILATION
// ======================================================

// AC: independent temperature hysteresis; never uses ventilation intervals.
void automaticACControl() {
  int relay = findRelayByFunction(FN_AC);
  if (relay < 0 || relayModes[relay] != MODE_AUTO || relayTests[relay].active) return;
  // Without a fresh reading, preserve the existing output command.
  bool fresh=acSensor==1?environmentSensorFresh():dhtSala2Fresh&&dhtSala2HasReading&&millis()-dhtSala2LastSuccessAt<=15000UL;
  float measured=acSensor==1?temperature:temperatureSala2;
  if (!fresh || !isfinite(measured)) return;
  if (measured >= acOnTemperature) setRelayState(relay + 1, true);
  else if (measured <= acOffTemperature) setRelayState(relay + 1, false);
}

void automaticVentilationControl() {
  int relay = findRelayByFunction(FN_VENTILATION);
  if (relay < 0 || relayModes[relay] != MODE_AUTO || relayTests[relay].active) return;

  unsigned long now = millis();
  bool temperatureEnabled = ventilationMode == VENT_TEMPERATURE || ventilationMode == VENT_COMBINED;
  bool intervalEnabled = ventilationMode == VENT_INTERVAL || ventilationMode == VENT_COMBINED;

  // La emergencia es un pulso limitado; nunca deja el cooler encendido indefinidamente.
  if (emergencyVentilationActive) {
    if (now - emergencyVentilationStart < ventilationEmergencyDuration) {
      setRelayState(relay + 1, true);
      return;
    }
    emergencyVentilationActive = false;
    lastEmergencyVentilationEnd = now;
    setRelayState(relay + 1, false);
  }

  if (temperatureEnabled && dhtReadingFresh && temperature > tempMax &&
      (lastEmergencyVentilationEnd == 0 || now - lastEmergencyVentilationEnd >= ventilationEmergencyCooldown)) {
    periodicVentilationActive = false;
    emergencyVentilationActive = true;
    emergencyVentilationStart = now;
    setRelayState(relay + 1, true);
    return;
  }

  if (!intervalEnabled) {
    periodicVentilationActive = false;
    setRelayState(relay + 1, false);
    return;
  }

  if (!periodicVentilationActive && now - lastVentilationCycle >= ventilationInterval) {
    periodicVentilationActive = true;
    ventilationCycleStart = now;
    lastVentilationCycle = now;
    setRelayState(relay + 1, true);
  }

  if (periodicVentilationActive && now - ventilationCycleStart >= ventilationDuration) {
    periodicVentilationActive = false;
    setRelayState(relay + 1, false);
  }

  if (!periodicVentilationActive) setRelayState(relay + 1, false);
}

// ======================================================
// ALL AUTOMATIONS
// ======================================================

void runAutomations() {
  // Evaluate every channel, including OFF: the latch follows the heater assignment.
  for(int i=0;i<4;i++)setRelayState(i+1,relayStates[i]);
  for(int i=0;i<4;i++){
    if(relayTests[i].expired(millis()))setRelayState(i+1,relayTests[i].stop());
  }

  automaticLightControl();

  if (!environmentConfig.enabled) automaticHeaterControl();

  automaticACControl();
  automaticVentilationControl();
  runEnvironmentControl();
}

// ======================================================
// DHT
// ======================================================

void readDHT() {
  const int channel = sensorReadSchedule.take(millis());
  if (channel < 0) return;
  GrowDHT* reader = channel == 0 ? dht : dhtSala2;
  float t = reader ? reader->readTemperature() : NAN;
  float h = reader ? reader->readHumidity() : NAN;
  const bool valid = GrowEnvironment::validReading(t, h);
  uint8_t error=reader?uint8_t(reader->lastError()):9;
  if(!valid&&error==0)error=8;
  sensorIncidentLog.observe(channel+1,channel==0?pinDHT:pinDHTSala2,valid,error,sensorObservation());
  if (channel == 0) {
    lastDHTRead = millis();
    dhtReadCount++;
    latestTemperature = t; latestHumidity = h;
    dhtReadingFresh = valid;
    if (valid) {
      temperature=t; humidity=h; dhtHasValidReading=true; dhtAvailable=true;
      lastDHTSuccessAt=millis(); dhtSuccessCount++; dhtConsecutiveFailures=0;
    } else {
      dhtFailureCount++; dhtConsecutiveFailures++;
      dhtAvailable=dhtHasValidReading && dhtConsecutiveFailures<DHT_FAILURE_THRESHOLD;
      if (reader && dhtConsecutiveFailures%DHT_REINITIALIZE_EVERY==0) {
        reader->begin(); dhtReinitializations++;
        sensorIncidentLog.readerRestart(1,sensorObservation());
      }
    }
  } else {
    dhtSala2ReadCount++;
    latestTemperatureSala2=t; latestHumiditySala2=h; dhtSala2Fresh=valid;
    if (valid) {
      temperatureSala2=t; humiditySala2=h; dhtSala2HasReading=true;
      dhtSala2LastSuccessAt=millis(); dhtSala2SuccessCount++; dhtSala2ConsecutiveFailures=0;
    } else {
      dhtSala2FailureCount++; dhtSala2ConsecutiveFailures++;
      if (reader && dhtSala2ConsecutiveFailures%DHT_REINITIALIZE_EVERY==0) {
        reader->begin(); dhtSala2Reinitializations++;
        sensorIncidentLog.readerRestart(2,sensorObservation());
      }
    }
  }
}

// ======================================================
// CORS
// ======================================================

void addCORS() {

  server.sendHeader(
    "Access-Control-Allow-Origin",
    "*"
  );

  server.sendHeader(
    "Access-Control-Allow-Methods",
    "GET,POST,OPTIONS"
  );

  server.sendHeader(
    "Access-Control-Allow-Headers",
    "Content-Type"
  );
}

// ======================================================
// API ROOT
// ======================================================

const char* dhtStateName() {
  if (dhtReadingFresh) return "ok";
  if (!dhtHasValidReading) return dhtReadCount == 0 ? "starting" : "offline";
  if (dhtConsecutiveFailures < DHT_FAILURE_THRESHOLD) return "intermittent";
  return "offline";
}

unsigned long dhtLastSuccessAgeSeconds() {
  if (!dhtHasValidReading) return 0;
  return (millis() - lastDHTSuccessAt) / 1000UL;
}

String roomSensorsJson() {
  const float currentT[]={latestTemperature,latestTemperatureSala2},currentH[]={latestHumidity,latestHumiditySala2};
  const float validT[]={temperature,temperatureSala2},validH[]={humidity,humiditySala2};
  const bool hasValid[]={dhtHasValidReading,dhtSala2HasReading};
  const bool fresh[]={environmentSensorFresh(),dhtSala2Fresh&&dhtSala2HasReading&&millis()-dhtSala2LastSuccessAt<=15000UL};
  const unsigned long at[]={lastDHTSuccessAt,dhtSala2LastSuccessAt};
  const unsigned long reads[]={dhtReadCount,dhtSala2ReadCount},successes[]={dhtSuccessCount,dhtSala2SuccessCount},failures[]={dhtFailureCount,dhtSala2FailureCount};
  const int pins[]={pinDHT,pinDHTSala2};
  String json;
  if (!json.reserve(1400)) return String();
  json=F("[");
  for(int i=0;i<2;i++){
    GrowDHT* reader=i==0?dht:dhtSala2;
    if(i)json+=',';
    json+=F("{\"room\":");json+=i+1;
    json+=F(",\"type\":\"AM2301\",\"pin\":\"");json+=pinToString(pins[i]);
    json+=F("\",\"configurable\":true,\"temperature\":");json+=isfinite(currentT[i])?String(currentT[i],1):String("null");
    json+=F(",\"humidity\":");json+=isfinite(currentH[i])?String(currentH[i],1):String("null");
    json+=F(",\"fresh\":");json+=fresh[i]?"true":"false";
    json+=F(",\"readStatus\":\"");
    json+=!reads[i]?"waiting":!isfinite(currentT[i])||!isfinite(currentH[i])?"read_failed":GrowEnvironment::validReading(currentT[i],currentH[i])?"valid":"out_of_range";
    json+=F("\",\"readCount\":");json+=reads[i];
    json+=F(",\"successCount\":");json+=successes[i];json+=F(",\"failureCount\":");json+=failures[i];
    json+=F(",\"lastSuccessAgeSeconds\":");json+=hasValid[i]?String((millis()-at[i])/1000UL):String("null");
    json+=F(",\"readError\":\"");json+=reader?reader->lastErrorName():"not_initialized";json+='"';
    json+=F(",\"readDurationUs\":");json+=reader?reader->lastReadMicros():0;
    json+=F(",\"reinitializations\":");json+=i==0?dhtReinitializations:dhtSala2Reinitializations;
    json+=F(",\"lastValid\":");
    if(hasValid[i]){
      json+=F("{\"temperature\":");json+=String(validT[i],1);json+=F(",\"humidity\":");json+=String(validH[i],1);
      json+=F(",\"ageSeconds\":");json+=(millis()-at[i])/1000UL;json+='}';
    }else json+=F("null");
    json+='}';
  }
  json+=']';return json;
}

void handleRoot() {

  String json = F("{");

  json += F("\"device\":\"");
  json += deviceName;

  json += F("\",\"version\":\"");
  json += firmwareVersion;

  json += F("\",\"endpoints\":[");

  json += F("\"/api/status\",");
  json += F("\"/api/hardware\",");
  json += F("\"/api/functions\",");
  json += F("\"/api/config\",");
  json += F("\"/api/relays\",");
  json += F("\"/api/relay\",");
  json += F("\"/api/diagnostics\",");
  json += F("\"/api/restart\"");

  json += F("]}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// API STATUS
// ======================================================

String buildStatusJson(uint8_t eventLimit,bool recovering) {

  String json;
  if (!json.reserve(3200 + eventLimit * 320)) return String();
  json = F("{");

  json += F("\"device\":\"");
  json += deviceName;

  json += F("\",\"version\":\"");
  json += firmwareVersion;

  json += F("\",\"online\":true,");

  // DHT

  json += F("\"temperature\":");

  if (dhtAvailable && dhtHasValidReading)
    json += String(
      temperature,
      1
    );
  else
    json += F("null");

  json += F(",\"humidity\":");

  if (dhtAvailable && dhtHasValidReading)
    json += String(
      humidity,
      1
    );
  else
    json += F("null");

  json += F(",\"dht\":{");
  json += F("\"state\":\"");
  json += dhtStateName();
  json += F("\",\"fresh\":");
  json += environmentSensorFresh() ? "true" : "false";
  json += F(",\"lastSuccessAgeSeconds\":");
  json += String(dhtLastSuccessAgeSeconds());
  json += F(",\"consecutiveFailures\":");
  json += String(dhtConsecutiveFailures);
  json += F(",\"readCount\":");
  json += String(dhtReadCount);
  json += F(",\"successCount\":");
  json += String(dhtSuccessCount);
  json += F(",\"failureCount\":");
  json += String(dhtFailureCount);
  json += F(",\"reinitializations\":");
  json += String(dhtReinitializations);
  json += F("}");

  // Soil

  json += F(",\"acSensor\":") + String(acSensor);
  json += F(",\"sensors\":") + roomSensorsJson();
  json += F(",\"environment\":") + environmentJsonWithEvents(eventLimit,recovering);
  json += F(",\"soil\":null");
  json += F(",\"soilEnabled\":false");

  // Relays

  json += F(",\"relays\":[");

  for (int i = 0; i < 4; i++) {

    json += F("{");

    json += F("\"id\":");
    json += String(i + 1);

    json += F(",\"pin\":\"");
    json += pinToString(
      relayPins[i]
    );

    json += F("\",\"function\":\"");
    json += functionToString(
      relayFunctions[i]
    );

    json += F("\",\"mode\":\"");
    json += modeToString(
      relayModes[i]
    );

    json += F("\",\"state\":");

    json +=
      relayStates[i]
        ? "true"
        : "false";

    json += F(",\"testing\":")+String(relayTests[i].active?"true":"false");
    json += F("}");

    if (i < 3)
      json += F(",");
  }

  json += F("]");

  // Time

  json += F(",\"timeSynced\":");

  json +=
    timeSynced
      ? "true"
      : "false";

  if (timeSynced) {

    json += F(",\"hour\":");
    json += String(
      roomHours()
    );

    json += F(",\"minute\":");
    json += String(
      roomMinutes()
    );
  }

  // Network

  json += F(",\"ip\":\"");

  json +=
    WiFi.localIP().toString();

  json += F("\"");

  json += F(",\"rssi\":");
  json += String(
    WiFi.RSSI()
  );

  json += F(",\"uptime\":");
  json += String(
    millis() / 1000
  );

  json += F("}");

  return json;
}
void handleApiStatus() {
  addCORS();
  const uint8_t limits[]={16,4,0};
  for (uint8_t limit : limits) {
    String json=buildStatusJson(limit,false);
    if (GrowJson::validObject(json.c_str(),json.length())) {
      server.send(200,"application/json",json); return;
    }
  }
  server.send(503,"application/json","{\"error\":\"status_memory_unavailable\"}");
}

// ======================================================
// API RELAYS
// ======================================================

void handleApiRelays() {

  String json =
    F("{\"supportedFunctions\":[\"none\",\"light\",\"ventilation\",\"heater\",\"pump\",\"extraction\",\"intake\",\"incubator\",\"ac\"],\"relays\":[");

  for (int i = 0; i < 4; i++) {

    json += F("{");

    json += F("\"id\":");
    json += String(i + 1);

    json += F(",\"pin\":\"");
    json += pinToString(
      relayPins[i]
    );

    json += F("\",\"function\":\"");
    json += functionToString(
      relayFunctions[i]
    );

    json += F("\",\"mode\":\"");
    json += modeToString(
      relayModes[i]
    );

    json += F("\",\"state\":");

    json +=
      relayStates[i]
        ? "true"
        : "false";

    json += F(",\"testing\":")+String(relayTests[i].active?"true":"false");
    json += F("}");

    if (i < 3)
      json += F(",");
  }

  json += F("]}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// MANUAL RELAY CONTROL
//
// POST:
// /api/relay?id=1&state=on
//
// Solo funciona si está en MANUAL.
// ======================================================

void handleApiSetRelay() {

  if (
    !server.hasArg("id") ||
    !server.hasArg("state")
  ) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"missing_parameters\"}"
    );

    return;
  }

  int relayId =
    server.arg("id").toInt();

  if (
    relayId < 1 ||
    relayId > 4
  ) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"invalid_relay\"}"
    );

    return;
  }

  int index =
    relayId - 1;

  if (
    relayModes[index] ==
    MODE_AUTO
  ) {

    addCORS();

    server.send(
      409,
      "application/json",
      "{\"ok\":false,\"error\":\"relay_in_auto_mode\"}"
    );

    return;
  }

  String state =
    server.arg("state");

  state.toLowerCase();

  bool newState;

  if (
    state == "on" ||
    state == "true" ||
    state == "1"
  ) {

    newState = true;
  }

  else if (
    state == "off" ||
    state == "false" ||
    state == "0"
  ) {

    newState = false;
  }

  else {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"invalid_state\"}"
    );

    return;
  }

  relayTests[index].active=false;
  if(!setRelayState(relayId,newState)){addCORS();server.send(409,"application/json","{\"error\":\"safety_lock_requires_review\"}");return;}
  if(relayFunctions[index]==FN_INCUBATOR)rememberIncubatorState(index,newState);
  runEnvironmentControl();

  String json =
    F("{\"ok\":true,\"relay\":") +
    String(relayId) +
    ",\"state\":" +
    String(
      newState
        ? "true"
        : "false"
    ) +
    "}";

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// SAFE DEVICE RESTART
// Respondemos antes de reiniciar para que la app pueda
// iniciar el seguimiento de reconexión.
// ======================================================

void handleApiRestart() {
  addCORS();
  server.send(
    200,
    "application/json",
    "{\"ok\":true,\"restarting\":true}"
  );
  restartRequested = true;
  restartRequestedAt = millis();
}

// ======================================================
// SENSOR DIAGNOSTICS
// ======================================================

const char* sensorDiagnosticError(uint8_t error) {
 const char* names[]={"none","not_started","line_held_low","response_low_timeout","response_high_timeout","data_timeout","checksum","unknown","out_of_range","not_initialized"};
 return error<10?names[error]:"unknown";
}
void SensorJsonWriter::send(const char* value) {if(text)*text+=value;else server.sendContent(value);}
void writeSensorEvent(const GrowSensors::Event& e,SensorJsonWriter& output) {
 char buffer[160];
 snprintf(buffer,sizeof(buffer),"{\"sequence\":%lu,\"atMs\":%lu,\"epoch\":%lu,\"kind\":%u,\"subject\":%u,\"value\":%ld}",
  (unsigned long)e.sequence,(unsigned long)e.at,(unsigned long)e.epoch,unsigned(e.kind),unsigned(e.subject),(long)e.value);
 output.send(buffer);
}
void writeSensorIncident(const GrowSensors::Incident& i,SensorJsonWriter& output) {
 char buffer[700];
 const auto& o=i.observation;String label=pinToString(i.gpio);
 snprintf(buffer,sizeof(buffer),"{\"id\":%lu,\"sensor\":%u,\"gpio\":%u,\"pin\":\"%s\",\"startedAtMs\":%lu,\"startedEpoch\":%lu,\"recoveredAtMs\":%lu,\"recoveredEpoch\":%lu,\"recovered\":%s,\"hadPriorReading\":%s,\"failures\":%lu,\"readerRestarts\":%lu,\"firstError\":\"%s\",\"lastError\":\"%s\",\"heap\":%lu,\"wifiStatus\":%u,\"rssi\":%d,\"relayMask\":%u,\"cloudActive\":%s,\"cloudStep\":%u,\"omittedBefore\":%u,\"before\":[",
 (unsigned long)i.id,unsigned(i.sensor),unsigned(i.gpio),label.c_str(),(unsigned long)i.startedAt,(unsigned long)i.startedEpoch,
 (unsigned long)i.recoveredAt,(unsigned long)i.recoveredEpoch,i.recovered?"true":"false",i.hadPriorReading?"true":"false",
 (unsigned long)i.failures,(unsigned long)i.readerRestarts,sensorDiagnosticError(i.firstError),sensorDiagnosticError(i.lastError),
 (unsigned long)o.heap,unsigned(o.wifi),int(o.rssi),unsigned(o.relays),o.cloudActive?"true":"false",unsigned(o.cloudStep),unsigned(i.omittedBefore));
 output.send(buffer);
 for(unsigned n=0;n<i.beforeCount;n++){if(n)output.send(",");writeSensorEvent(i.before[n],output);}
 output.send("]}");
}
void streamSensorEvent(const GrowSensors::Event& e) {SensorJsonWriter output;writeSensorEvent(e,output);}
void streamSensorIncident(const GrowSensors::Incident& i) {SensorJsonWriter output;writeSensorIncident(i,output);}
void loadSensorDiagnosticPairing() {
 EEPROM.get(EEPROM_SENSOR_DIAGNOSTIC_PAIRING,sensorDiagnosticPairing);
 sensorDiagnosticPairing.workspace[36]=0;sensorDiagnosticPairing.device[80]=0;sensorDiagnosticPairing.token[64]=0;
 bool valid=sensorDiagnosticPairing.magic==0x53494C31&&strlen(sensorDiagnosticPairing.workspace)==36&&strlen(sensorDiagnosticPairing.token)==64&&strlen(sensorDiagnosticPairing.device)>0;
 for(unsigned n=0;n<strlen(sensorDiagnosticPairing.token);n++)if(!isxdigit(sensorDiagnosticPairing.token[n]))valid=false;
 if(!valid)memset(&sensorDiagnosticPairing,0,sizeof(sensorDiagnosticPairing));
}
String sensorDiagnosticCloudStatus() {
 bool paired=sensorDiagnosticPairing.magic==0x53494C31;
 const char* state=!paired?"unconfigured":sensorCloudBlocked?"blocked":sensorCloudInFlight?"publishing":WiFi.status()!=WL_CONNECTED?"offline":cloudUtcEpoch()<1700000000?"waiting_clock":sensorCloudFailures?"retrying":sensorCloudHadSuccess?"connected":"ready";
 String json=F("{\"configured\":");json+=paired?"true":"false";
 json+=F(",\"workspaceId\":\"");json+=paired?sensorDiagnosticPairing.workspace:"";
 json+=F("\",\"deviceKey\":\"");json+=paired?sensorDiagnosticPairing.device:"";
 json+=F("\",\"state\":\"");json+=state;json+=F("\",\"lastResult\":");json+=sensorCloudLastResult;
 json+=F(",\"lastSuccessAgeSeconds\":");json+=sensorCloudHadSuccess?String((millis()-sensorCloudLastSuccess)/1000UL):String("null");
 json+='}';return json;
}
void handleSensorDiagnosticCloud(){addCORS();server.send(200,"application/json",sensorDiagnosticCloudStatus());}
void pairSensorDiagnosticCloud(){
 String workspace=server.arg("workspaceId"),device=server.arg("deviceKey"),token=server.arg("token");
 bool valid=workspace.length()==36&&device.length()>0&&device.length()<=80&&token.length()==64;
 for(unsigned n=0;n<workspace.length();n++)if((n==8||n==13||n==18||n==23)?workspace[n]!='-':!isxdigit(workspace[n]))valid=false;
 for(unsigned n=0;n<device.length();n++)if(!isalnum(device[n])&&device[n]!='.'&&device[n]!=':'&&device[n]!='-'&&device[n]!='_')valid=false;
 for(unsigned n=0;n<token.length();n++)if(!isxdigit(token[n]))valid=false;
 if(!valid){addCORS();server.send(400,"application/json","{\"error\":\"invalid_diagnostic_pairing\"}");return;}
 SensorDiagnosticPairing next={};next.magic=0x53494C31;workspace.toCharArray(next.workspace,sizeof(next.workspace));device.toCharArray(next.device,sizeof(next.device));token.toCharArray(next.token,sizeof(next.token));
 EEPROM.put(EEPROM_SENSOR_DIAGNOSTIC_PAIRING,next);
 if(!EEPROM.commit()){addCORS();server.send(500,"application/json","{\"error\":\"diagnostic_pairing_save_failed\"}");return;}
 if(sensorCloudInFlight)cloudTransport.cancel();sensorCloudInFlight=false;
 sensorDiagnosticPairing=next;sensorCloudBlocked=!cloudSchedulerReady;sensorCloudAttempted=false;sensorCloudFailures=0;sensorCloudLastResult=cloudSchedulerReady?0:-10;sensorCloudHadSuccess=false;
 sensorIncidentSync=GrowSensors::IncidentSync();handleSensorDiagnosticCloud();
}
void appendDiagnosticHealth(String& json){
 const float t[]={latestTemperature,latestTemperatureSala2},h[]={latestHumidity,latestHumiditySala2};
 const uint32_t reads[]={dhtReadCount,dhtSala2ReadCount},ok[]={dhtSuccessCount,dhtSala2SuccessCount},failed[]={dhtFailureCount,dhtSala2FailureCount};
 json+=F(",\"sensors\":[");
 for(unsigned n=0;n<2;n++){
  if(n)json+=',';char buffer[240],temperatureText[20],humidityText[20];
  if(isfinite(t[n]))snprintf(temperatureText,sizeof(temperatureText),"%.1f",double(t[n]));else strcpy(temperatureText,"null");
  if(isfinite(h[n]))snprintf(humidityText,sizeof(humidityText),"%.1f",double(h[n]));else strcpy(humidityText,"null");
  snprintf(buffer,sizeof(buffer),"{\"room\":%u,\"fresh\":%s,\"temperature\":%s,\"humidity\":%s,\"readCount\":%lu,\"successCount\":%lu,\"failureCount\":%lu}",n+1,supervisedSensorFresh(n+1)?"true":"false",temperatureText,humidityText,(unsigned long)reads[n],(unsigned long)ok[n],(unsigned long)failed[n]);json+=buffer;
 }json+=']';
}
void runSensorDiagnosticCloud(){
 const uint32_t now=millis();
 if(sensorCloudInFlight){
  if(cloudTransport.active()){cloudWorking=true;cloudTransport.poll();cloudWorking=false;}
  if(!cloudTransport.active()){
   sensorCloudInFlight=false;sensorCloudLastResult=cloudTransport.result;
   if(sensorCloudLastResult>=200&&sensorCloudLastResult<300){sensorCloudHadSuccess=true;sensorCloudLastSuccess=now;sensorCloudFailures=0;sensorIncidentSync.acknowledge();}
   else{sensorCloudFailures++;if(sensorCloudLastResult==401||sensorCloudLastResult==403)sensorCloudBlocked=true;}
   sensorDiagnosticEvent(GrowSensors::DiagnosticCloudFinished,0,sensorCloudLastResult);
  }return;
 }
 if(sensorDiagnosticPairing.magic!=0x53494C31||sensorCloudBlocked||!cloudSchedulerReady||cloudTransport.active()||cloudWasActive||WiFi.status()!=WL_CONNECTED||cloudUtcEpoch()<1700000000)return;
 if(sensorCloudAttempted&&!GrowCloud::expired(now,sensorCloudLastAttempt,GrowCloud::retryDelay(sensorCloudFailures)))return;
 sensorCloudAttempted=true;sensorCloudLastAttempt=now;
 const GrowSensors::Incident* incident=sensorIncidentSync.capture(sensorIncidentLog);
 String body;if(!body.reserve(2200)){sensorCloudFailures++;sensorCloudLastResult=-12;return;}
 body=F("{\"p_workspace_id\":\"");body+=sensorDiagnosticPairing.workspace;body+=F("\",\"p_device_key\":\"");body+=sensorDiagnosticPairing.device;
 body+=F("\",\"p_token\":\"");body+=sensorDiagnosticPairing.token;body+=F("\",\"p_report\":{\"schemaVersion\":1,\"bootId\":");body+=environmentBootId;
 body+=F(",\"uptimeMs\":");body+=millis();body+=F(",\"epoch\":");body+=cloudUtcEpoch();body+=F(",\"firmware\":\"");body+=firmwareVersion;
 body+=F("\",\"powerCycleSupported\":false,\"evictedIncidents\":");body+=sensorIncidentLog.evictedIncidents;body+=F(",\"incidents\":[");
 if(incident){SensorJsonWriter output;output.text=&body;writeSensorIncident(*incident,output);}
 body+=']';appendDiagnosticHealth(body);body+=F("}}");
 if(!GrowJson::validObject(body.c_str(),body.length())){sensorCloudFailures++;sensorCloudLastResult=-12;return;}
 String request="POST /rest/v1/rpc/ingest_sensor_diagnostic_report HTTP/1.1\r\nHost: "+String(cloudHost)+"\r\napikey: "+String(cloudPublishableKey)+"\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+String(body.length())+"\r\n\r\n";
 if(!request.concat(body)){sensorCloudFailures++;sensorCloudLastResult=-12;return;}
 // Free the token-bearing body before TLS allocations begin on the next poll.
 for(size_t n=0;n<body.length();n++)body.setCharAt(n,0);body=String();
 if(cloudTransport.start(cloudHost,std::move(request),cloudUtcEpoch())){sensorCloudInFlight=true;sensorDiagnosticEvent(GrowSensors::DiagnosticCloudStarted,0,0);}
}

void handleSensorIncidents() {
 addCORS();
 if(!server.chunkedResponseModeStart(200,"application/json"))return;
 char buffer[360];
 snprintf(buffer,sizeof(buffer),"{\"schemaVersion\":1,\"bootId\":%lu,\"uptimeMs\":%lu,\"epoch\":%lu,\"firmware\":\"%s\",\"powerCycleSupported\":false,\"contextWindowMs\":120000,\"completedCapacity\":4,\"eventCapacity\":48,\"evictedEvents\":%lu,\"evictedIncidents\":%lu,\"incidents\":[",
 (unsigned long)environmentBootId,(unsigned long)millis(),(unsigned long)cloudUtcEpoch(),firmwareVersion,(unsigned long)sensorIncidentLog.evictedEvents,(unsigned long)sensorIncidentLog.evictedIncidents);
 server.sendContent(buffer);bool first=true;
 for(const auto& i:sensorIncidentLog.active)if(i.id){if(!first)server.sendContent(",");first=false;streamSensorIncident(i);}
 for(const auto& i:sensorIncidentLog.completed)if(i.id){if(!first)server.sendContent(",");first=false;streamSensorIncident(i);}
 server.sendContent("],\"diagnosticCloud\":");server.sendContent(sensorDiagnosticCloudStatus());
 server.sendContent(",\"recentEvents\":[");
 for(unsigned n=0;n<sensorIncidentLog.recentCount;n++){
  if(n)server.sendContent(",");
  streamSensorEvent(sensorIncidentLog.recent[(sensorIncidentLog.recentNext+GrowSensors::IncidentLog::RecentCapacity-sensorIncidentLog.recentCount+n)%GrowSensors::IncidentLog::RecentCapacity]);
 }
 server.sendContent("]");String health;appendDiagnosticHealth(health);server.sendContent(health);server.sendContent("}");server.chunkedResponseFinalize();
}

void handleApiDiagnostics() {
  String json = F("{\"dht\":{");
  json += F("\"type\":\"DHT21\",\"pin\":\"");
  json += pinToString(pinDHT);
  json += F("\",\"state\":\"");
  json += dhtStateName();
  json += F("\",\"fresh\":");
  json += dhtReadingFresh ? "true" : "false";
  json += F(",\"available\":");
  json += dhtAvailable ? "true" : "false";
  json += F(",\"lastSuccessAgeSeconds\":");
  json += String(dhtLastSuccessAgeSeconds());
  json += F(",\"readCount\":");
  json += String(dhtReadCount);
  json += F(",\"successCount\":");
  json += String(dhtSuccessCount);
  json += F(",\"failureCount\":");
  json += String(dhtFailureCount);
  json += F(",\"consecutiveFailures\":");
  json += String(dhtConsecutiveFailures);
  json += F(",\"reinitializations\":");
  json += String(dhtReinitializations);
  json += F("},\"sensors\":") + roomSensorsJson() + '}';
  addCORS();
  server.send(200, "application/json", json);
}

// ======================================================
// FUNCTIONS GET
// ======================================================

void handleApiFunctions() {

  String json =
    F("{\"supportedFunctions\":[\"none\",\"light\",\"ventilation\",\"heater\",\"pump\",\"extraction\",\"intake\",\"incubator\",\"ac\"],\"relays\":[");

  for (int i = 0; i < 4; i++) {

    json += F("{");

    json += F("\"id\":");
    json += String(i + 1);

    json += F(",\"function\":\"");
    json += functionToString(
      relayFunctions[i]
    );

    json += F("\",\"mode\":\"");
    json += modeToString(
      relayModes[i]
    );

    json += F("\"}");

    if (i < 3)
      json += F(",");
  }

  json += F("],");

  json += F("\"allowedFunctions\":[");

  json += F("\"none\",");
  json += F("\"light\",");
  json += F("\"ventilation\",");
  json += F("\"heater\",");
  json += F("\"pump\",\"extraction\",\"intake\",\"incubator\",\"ac\"");

  json += F("],");

  json += F("\"allowedModes\":[");
  json += F("\"manual\",");
  json += F("\"auto\"");
  json += F("]");

  json += F("}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// FUNCTIONS POST
//
// Ejemplo:
//
// /api/functions?
// relay=1&function=light&mode=auto
// ======================================================

void handleApiSetFunctions() {

  if (!server.hasArg("relay")) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"missing_relay\"}"
    );

    return;
  }

  int relayId =
    server.arg("relay").toInt();

  if (
    relayId < 1 ||
    relayId > 4
  ) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"invalid_relay\"}"
    );

    return;
  }

  int index =
    relayId - 1;

  RelayFunction newFunction =
    relayFunctions[index];

  RelayMode newMode =
    relayModes[index];

  if (
    server.hasArg("function")
  ) {

    String functionArg =
      server.arg("function");

    functionArg.toLowerCase();

    bool validFunction =
      functionArg == "none" ||
      functionArg == "light" ||
      functionArg == "ventilation" ||
      functionArg == "heater" ||
      functionArg == "pump" || functionArg == "extraction" || functionArg == "intake" || functionArg == "incubator" || functionArg == "ac";

    if (!validFunction) {

      addCORS();

      server.send(
        400,
        "application/json",
        "{\"ok\":false,\"error\":\"invalid_function\"}"
      );

      return;
    }

    newFunction =
      stringToFunction(
        functionArg
      );

    // Light supports multiple independently controlled channels.

    if (
      newFunction != FN_NONE && newFunction != FN_LIGHT
    ) {

      for (int i = 0; i < 4; i++) {

        if (
          i != index &&
          relayFunctions[i] ==
            newFunction
        ) {

          addCORS();

          server.send(
            409,
            "application/json",
            "{\"ok\":false,\"error\":\"function_already_assigned\"}"
          );

          return;
        }
      }
    }
  }

  if (
    server.hasArg("mode")
  ) {

    String modeArg =
      server.arg("mode");

    modeArg.toLowerCase();

    if (
      modeArg != "auto" &&
      modeArg != "manual"
    ) {

      addCORS();

      server.send(
        400,
        "application/json",
        "{\"ok\":false,\"error\":\"invalid_mode\"}"
      );

      return;
    }

    newMode =
      stringToMode(
        modeArg
      );
  }

  // Incubator has no automatic strategy defined yet.
  if(newFunction==FN_INCUBATOR)newMode=MODE_MANUAL;
  relayTests[index].active=false;
  bool roleChanged=relayFunctions[index]!=newFunction;
  bool modeChanged=relayModes[index]!=newMode;
  if(roleChanged)rememberIncubatorState(index,false);
  relayFunctions[index] =
    newFunction;

  relayModes[index] =
    newMode;

  // Al cambiar configuración dejamos el relay
  // apagado antes de que la automatización decida.

  if(roleChanged||modeChanged)setRelayState(relayId,false);

  if(roleChanged)relaySafety[index].reset();
  saveFunctionConfig();

  runAutomations();

  String json = F("{");

  json += F("\"ok\":true,");

  json += F("\"relay\":");
  json += String(relayId);

  json += F(",\"function\":\"");
  json += functionToString(
    newFunction
  );

  json += F("\",\"mode\":\"");
  json += modeToString(
    newMode
  );

  json += F("\"}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// CONFIG GET
// ======================================================

void handleApiConfig() {

  String json = F("{");

  json += F("\"lightChannels\":[");
  for(int i=0;i<4;i++) {
    if(i) json+=F(",");
    json+=F("{\"relay\":")+String(i+1)+",\"independent\":"+(lightChannels[i].independent?String("true"):String("false"))+",\"hour\":"+String(lightChannels[i].hour)+",\"minute\":"+String(lightChannels[i].minute)+",\"duration\":"+String(lightChannels[i].duration)+"}";
  }
  json+=F("],");
  json += F("\"lightStartHour\":");
  json += String(
    lightStartHour
  );

  json += F(",\"lightStartMinute\":");
  json += String(
    lightStartMinute
  );

  json += F(",\"lightDurationHours\":");
  json += String(
    lightDurationHours
  );

  json += F(",\"lightTransitionActive\":");
  json += lightTransitionMode == LIGHT_TRANSITION_NONE ? "false" : "true";

  json += F(",\"lightTransitionMode\":\"");
  if (lightTransitionMode == LIGHT_TRANSITION_HOLD_ON) json += F("hold_on");
  else if (lightTransitionMode == LIGHT_TRANSITION_WAIT_START) json += F("wait_start");
  else json += F("none");
  json += F("\"");

  json += F(",\"lightTransitionUntil\":");
  json += String(lightTransitionUntil);

  json += F(",\"acSensor\":") + String(acSensor);
  json += F(",\"acOffTemperature\":");
  json += String(acOffTemperature, 1);
  json += F(",\"acOnTemperature\":");
  json += String(acOnTemperature, 1);
  json += F(",\"tempMin\":");
  json += String(
    tempMin,
    1
  );

  json += F(",\"tempMax\":");
  json += String(
    tempMax,
    1
  );

  json += F(",\"ventilationIntervalMinutes\":");
  json += String(
    ventilationInterval /
    60000UL
  );

  json += F(",\"ventilationDurationMinutes\":");
  json += String(
    ventilationDuration /
    60000UL
  );

  json += F(",\"ventilationEmergencyDurationMinutes\":");
  json += String(ventilationEmergencyDuration / 60000UL);

  json += F(",\"ventilationMode\":\"");
  if (ventilationMode == VENT_INTERVAL) json += F("interval");
  else if (ventilationMode == VENT_TEMPERATURE) json += F("temperature");
  else json += F("combined");
  json += F("\"");

  json += F("}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// CONFIG POST
//
// hora=18
// min=0
// dur=12
// tmin=23
// tmax=27
// ======================================================

void handleApiSetConfig() {
  int proposedACSensor=acSensor;
  if(server.hasArg("acSensor")){
    String sensor=server.arg("acSensor");
    if(sensor!="1"&&sensor!="2"){
      addCORS();server.send(400,"application/json","{\"error\":\"invalid_ac_sensor\"}");return;
    }
    proposedACSensor=sensor.toInt();
  }
  // Reject invalid AC thresholds before changing any active configuration.
  float acOff = acOffTemperature, acOn = acOnTemperature;
  if (server.hasArg("acOff")) {
    String value = server.arg("acOff");
    char *end;
    acOff = strtof(value.c_str(), &end);
    if (end == value.c_str() || *end != '\0') acOff = NAN;
  }
  if (server.hasArg("acOn")) {
    String value = server.arg("acOn");
    char *end;
    acOn = strtof(value.c_str(), &end);
    if (end == value.c_str() || *end != '\0') acOn = NAN;
  }
  if (!isfinite(acOff) || !isfinite(acOn) || acOff < 0 || acOn > 50 || acOff >= acOn) {
    addCORS();
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_ac_temperature_range\"}");
    return;
  }

  float proposedMin=server.hasArg("tmin")?server.arg("tmin").toFloat():tempMin;
  float proposedMax=server.hasArg("tmax")?server.arg("tmax").toFloat():tempMax;
  if(!isfinite(proposedMin)||!isfinite(proposedMax)||proposedMin<0||proposedMax>50||proposedMax<=proposedMin||
     (environmentConfig.enabled&&(proposedMin<=environmentConfig.criticalCold||proposedMax>=environmentConfig.criticalHot))) {
    addCORS(); server.send(400,"application/json","{\"error\":\"invalid_temperature_range\"}"); return;
  }

  if(server.hasArg("relay")) {
    int index=server.arg("relay").toInt()-1;
    if(index<0||index>=4||relayFunctions[index]!=FN_LIGHT) {addCORS();server.send(400,"application/json","{\"ok\":false,\"error\":\"invalid_light_channel\"}");return;}
    LightChannelConfig value=lightChannels[index];
    value.independent=server.hasArg("independent")&&server.arg("independent")=="1";
    if(value.independent) {
      if(!server.hasArg("hora")||!server.hasArg("min")||!server.hasArg("dur")) {addCORS();server.send(400,"application/json","{\"ok\":false,\"error\":\"invalid_light_schedule\"}");return;}
      value.hour=server.arg("hora").toInt();value.minute=server.arg("min").toInt();value.duration=server.arg("dur").toInt();
      if(value.hour<0||value.hour>23||value.minute<0||value.minute>59||value.duration<1||value.duration>24) {addCORS();server.send(400,"application/json","{\"ok\":false,\"error\":\"invalid_light_schedule\"}");return;}
    }
    lightChannels[index]=value;saveLightChannels();runAutomations();addCORS();server.send(200,"application/json","{\"ok\":true}");return;
  }
  int lightRelay = -1;
  for(int i=0;i<4;i++) if(relayFunctions[i]==FN_LIGHT&&relayModes[i]==MODE_AUTO&&!lightChannels[i].independent) {lightRelay=i;break;}
  bool lightWasOn = lightRelay >= 0 && relayStates[lightRelay];

  if (server.hasArg("hora")) {

    lightStartHour =
      constrain(
        server.arg("hora").toInt(),
        0,
        23
      );
  }

  if (server.hasArg("min")) {

    lightStartMinute =
      constrain(
        server.arg("min").toInt(),
        0,
        59
      );
  }

  if (server.hasArg("dur")) {

    lightDurationHours =
      constrain(
        server.arg("dur").toInt(),
        1,
        24
      );
  }

  if (server.hasArg("tmin")) {

    tempMin =
      server.arg("tmin").toFloat();
  }

  if (server.hasArg("tmax")) {

    tempMax =
      server.arg("tmax").toFloat();
  }

  if (server.hasArg("ventMode")) {
    String mode = server.arg("ventMode");
    if (mode == "interval") ventilationMode = VENT_INTERVAL;
    else if (mode == "temperature") ventilationMode = VENT_TEMPERATURE;
    else if (mode == "combined") ventilationMode = VENT_COMBINED;
    else {
      addCORS();
      server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_ventilation_mode\"}");
      return;
    }
  }

  unsigned int intervalMinutes = ventilationInterval / 60000UL;
  unsigned int durationMinutes = ventilationDuration / 60000UL;
  unsigned int emergencyMinutes = ventilationEmergencyDuration / 60000UL;
  if (server.hasArg("ventInterval")) intervalMinutes = server.arg("ventInterval").toInt();
  if (server.hasArg("ventDuration")) durationMinutes = server.arg("ventDuration").toInt();
  if (server.hasArg("ventEmergencyDuration")) emergencyMinutes = server.arg("ventEmergencyDuration").toInt();
  if (intervalMinutes < 1 || intervalMinutes > 1440 || durationMinutes < 1 ||
      durationMinutes > 60 || durationMinutes >= intervalMinutes ||
      emergencyMinutes < 1 || emergencyMinutes > 10) {
    addCORS();
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_ventilation_config\"}");
    return;
  }

  bool extendedTransition = server.hasArg("extendedTransition") &&
    (server.arg("extendedTransition") == "1" || server.arg("extendedTransition") == "true");

  lightTransitionMode = LIGHT_TRANSITION_NONE;
  lightTransitionUntil = 0;

  if (extendedTransition && timeSynced && lightRelay >= 0 && relayModes[lightRelay] == MODE_AUTO) {
    int currentMinute = roomHours() * 60 + roomMinutes();
    int newStartMinute = lightStartHour * 60 + lightStartMinute;
    int newEndMinute = (newStartMinute + lightDurationHours * 60) % 1440;
    int targetMinute = lightWasOn ? newEndMinute : newStartMinute;
    int minutesUntilTarget = (targetMinute - currentMinute + 1440) % 1440;
    if (minutesUntilTarget == 0) minutesUntilTarget = 1440;
    lightTransitionMode = lightWasOn
      ? LIGHT_TRANSITION_HOLD_ON
      : LIGHT_TRANSITION_WAIT_START;
    lightTransitionUntil = roomEpoch() + (unsigned long) minutesUntilTarget * 60UL;
  }
  ventilationInterval = (unsigned long) intervalMinutes * 60000UL;
  ventilationDuration = (unsigned long) durationMinutes * 60000UL;
  ventilationEmergencyDuration = (unsigned long) emergencyMinutes * 60000UL;

  if (
    tempMin < 0 ||
    tempMin > 50 ||
    tempMax < 0 ||
    tempMax > 50 ||
    tempMax <= tempMin
  ) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"invalid_temperature_range\"}"
    );

    return;
  }

  acOffTemperature = acOff;
  acOnTemperature = acOn;
  acSensor=proposedACSensor;
  saveControlConfig();

  runAutomations();

  addCORS();

  server.send(
    200,
    "application/json",
    lightTransitionMode == LIGHT_TRANSITION_NONE
      ? "{\"ok\":true,\"lightTransitionActive\":false}"
      : "{\"ok\":true,\"lightTransitionActive\":true}"
  );
}

// ======================================================
// HARDWARE GET
// ======================================================

void handleApiHardware() {

  String json = F("{");

  json +=
    F("\"board\":\"Wemos D1 R1 ESP8266\",");

  GrowPins::Selection configuredSelection; EEPROM.get(EEPROM_PIN_SELECTION,configuredSelection);
  const char* configuredKeys[]={"dht","dht2","relay1","relay2","relay3","relay4"};
  const int configuredAddresses[]={EEPROM_PIN_DHT,EEPROM_SECOND_DHT_PIN,EEPROM_PIN_RELAY1,EEPROM_PIN_RELAY2,EEPROM_PIN_RELAY3,EEPROM_PIN_RELAY4};
  json += F("\"configuredPins\":{");
  for(unsigned i=0;i<6;i++) {
    int gpio;EEPROM.get(configuredAddresses[i],gpio);
    if(i)json+=',';
    json+='"';json+=configuredKeys[i];json+=F("\":\"");json+=configuredSelection.label(i,gpio);json+='"';
  }
  json+=F("},");
  json += F("\"sensors\":") + roomSensorsJson() + ',';

  json += F("\"dht\":{");

  json += F("\"type\":\"DHT21\",");
  json += F("\"pin\":\"");
  json += pinToString(pinDHT);
  json += F("\",");
  json += F("\"configurable\":true");

  json += F("},");

  json += F("\"soil\":{");

  json += F("\"type\":\"analog\",");
  json += F("\"pin\":\"A0\",");
  json += F("\"enabled\":false,");
  json += F("\"configurable\":false");

  json += F("},");

  json += F("\"relays\":[");

  for (int i = 0; i < 4; i++) {

    json += F("{");

    json += F("\"id\":");
    json += String(i + 1);

    json += F(",\"pin\":\"");
    json += pinToString(
      relayPins[i]
    );

    json += F("\",\"gpio\":")+String(relayPins[i])+F(",\"outputHigh\":")+String(digitalRead(relayPins[i])==HIGH?"true":"false");
    json += F("}");

    if (i < 3)
      json += F(",");
  }

  json += F("],");

  json += F("\"allowedDigitalPins\":[");
  bool firstPin=true;
  for(unsigned i=0;i<GrowPins::count;i++)if(GrowPins::pins[i].assignable){
    if(!firstPin)json+=',';firstPin=false;
    json+='\"';json+=GrowPins::pins[i].name;json+='\"';
  }
  json += F("],\"digitalPins\":[");
  for(unsigned i=0;i<GrowPins::count;i++){
    const auto& pin=GrowPins::pins[i];if(i)json+=',';
    json+=F("{\"name\":\"");json+=pin.name;
    json+=F("\",\"gpio\":");json+=pin.gpio;
    json+=F(",\"assignable\":");json+=pin.assignable?"true":"false";
    json+=F(",\"note\":\"");json+=pin.note;json+=F("\"}");
  }
  json += F("]");

  json += F("}");

  addCORS();

  server.send(
    200,
    "application/json",
    json
  );
}

// ======================================================
// HARDWARE POST
// ======================================================

void handleApiSetHardware() {
  int newSecondDHT=server.hasArg("dht2")?stringToPin(server.arg("dht2")):pinDHTSala2;

  int newDHT =
    pinDHT;

  int newRelays[4] = {

    relayPins[0],
    relayPins[1],
    relayPins[2],
    relayPins[3]
  };

  if (
    server.hasArg("dht")
  ) {

    newDHT =
      stringToPin(
        server.arg("dht")
      );
  }

  for (int i = 0; i < 4; i++) {

    String argName =
      "relay" +
      String(i + 1);

    if (
      server.hasArg(argName)
    ) {

      newRelays[i] =
        stringToPin(
          server.arg(argName)
        );
    }
  }

  if (
    newSecondDHT < 0 ||
    !pinConfigurationValid(
      newDHT,
      newRelays[0],
      newRelays[1],
      newRelays[2],
      newRelays[3],
      newSecondDHT
    )
  ) {

    addCORS();

    server.send(
      400,
      "application/json",
      "{\"ok\":false,\"error\":\"invalid_or_duplicated_pin\"}"
    );

    return;
  }

  // Store exact board labels as well as GPIOs; aliases do not move live outputs.
  GrowPins::Selection nextSelection;
  const int nextPins[]={newDHT,newSecondDHT,newRelays[0],newRelays[1],newRelays[2],newRelays[3]};
  const int activePins[]={pinDHT,pinDHTSala2,relayPins[0],relayPins[1],relayPins[2],relayPins[3]};
  const char* keys[]={"dht","dht2","relay1","relay2","relay3","relay4"};
  bool restartRequired=false;
  for(unsigned i=0;i<6;i++) {
    String label=server.hasArg(keys[i])?server.arg(keys[i]):String(pinSelection.label(i,activePins[i]));
    label.toUpperCase(); nextSelection.set(i,label.c_str());
    if(nextPins[i]!=activePins[i]) restartRequired=true;
  }
  EEPROM.put(EEPROM_PIN_SELECTION,nextSelection);
  // Persist the next map without moving live outputs. It applies at restart.
  EEPROM.put(EEPROM_PIN_DHT,newDHT);
  EEPROM.put(EEPROM_SECOND_DHT_PIN,newSecondDHT);
  int secondMagic=SECOND_DHT_MAGIC;EEPROM.put(EEPROM_SECOND_DHT_MAGIC,secondMagic);
  for(int i=0;i<4;i++)EEPROM.put(EEPROM_PIN_RELAY1+i*4,newRelays[i]);
  int magic=HW_MAGIC_VALUE;EEPROM.put(EEPROM_HW_MAGIC,magic);
  if(!EEPROM.commit()) {addCORS();server.send(500,"application/json","{\"ok\":false,\"error\":\"hardware_save_failed\"}");return;}
  if(!restartRequired) pinSelection=nextSelection;

  addCORS();

  server.send(
    200,
    "application/json",
    String("{\"ok\":true,\"restartRequired\":")+(restartRequired?"true":"false")+"}"
  );
}

// ======================================================
// OPTIONS
// ======================================================

void handleOptions() {

  addCORS();

  server.send(
    204,
    "text/plain",
    ""
  );
}

// ======================================================
// WIFI
// ======================================================

void connectWiFi() {

  WiFi.mode(
    WIFI_STA
  );

  WiFi.hostname(
    deviceName
  );

  WiFi.begin(
    ssid,
    password
  );

  if (!environmentBootId) { environmentBootId=ESP.random(); if(!environmentBootId) environmentBootId=1; }

  unsigned long start =
    millis();

  while (
    WiFi.status() !=
      WL_CONNECTED &&
    millis() - start <
      15000
  ) {

    readDHT();
    runAutomations();
    delay(500);

  }

}

// ======================================================
// SETUP
// ======================================================

void setup() {

  delay(200);

  EEPROM.begin(
    EEPROM_SIZE
  );

  loadHardwareConfig();

  loadFunctionConfig();

  loadControlConfig();
  loadLightChannels();
  loadEnvironmentConfig();
  loadCloudPairing();
  loadSensorDiagnosticPairing();
  // BearSSL yields during certificate work. Keep existing output control serviced
  // from CONT context; DHT reads remain outside this short callback.
  cloudSchedulerReady=schedule_recurrent_function_us([](){if(cloudWorking)runAutomations();return true;},200000);
  if(!cloudSchedulerReady){cloudBlocked=true;cloudLastResult=-10;sensorCloudBlocked=true;sensorCloudLastResult=-10;}
  ESP.rtcUserMemoryRead(0,reinterpret_cast<uint32_t*>(&cloudFault),sizeof(cloudFault));
  String resetReason=ESP.getResetReason();
  if(cloudPairing.magic==0x47524331&&(resetReason.indexOf("Watchdog")>=0||resetReason.indexOf("Exception")>=0||cloudFault.magic==0x47524631)){cloudBlocked=true;cloudLastResult=-11;}

  if(resetReason.indexOf("Watchdog")>=0||resetReason.indexOf("Exception")>=0||cloudFault.magic==0x47524631){sensorCloudBlocked=true;sensorCloudLastResult=-11;}

  // GPIO1 is relay D1: disable UART before assigning relay outputs.
  Serial.end();
  loadIncubatorState();
  initializeHardware();
  sensorDiagnosticEvent(GrowSensors::Boot,0,0);
  observeDiagnosticWifi();
  for(int i=0;i<4;i++)if(relayFunctions[i]==FN_INCUBATOR&&relayModes[i]==MODE_MANUAL)
    setRelayState(i+1,incubatorState.on(i));

  connectWiFi();

  // ----------------------------------------------------
  // NTP
  // ----------------------------------------------------

  configTime(0,0,"pool.ntp.org");

  // ----------------------------------------------------
  // API
  // ----------------------------------------------------

  server.on("/api/relay/test", HTTP_POST, handleRelayTest);
  server.on("/api/relay/test", HTTP_OPTIONS, handleOptions);
  server.on("/api/environment/cloud", HTTP_GET, handleCloudStatus);
  server.on("/api/environment/cloud", HTTP_POST, handleCloudPairing);
  server.on("/api/environment/cloud", HTTP_OPTIONS, handleOptions);
  server.on("/api/environment", HTTP_GET, handleEnvironment);
  server.on("/api/environment", HTTP_POST, handleSetEnvironment);
  server.on("/api/environment", HTTP_OPTIONS, handleOptions);
  server.on("/api/environment/acknowledge", HTTP_POST, handleAcknowledgeEnvironment);
  server.on("/api/environment/acknowledge", HTTP_OPTIONS, handleOptions);

  server.on(
    "/",
    HTTP_GET,
    handleRoot
  );

  server.on(
    "/api/status",
    HTTP_GET,
    handleApiStatus
  );

  server.on(
    "/api/relays",
    HTTP_GET,
    handleApiRelays
  );

  server.on(
    "/api/relay",
    HTTP_POST,
    handleApiSetRelay
  );

  server.on(
    "/api/functions",
    HTTP_GET,
    handleApiFunctions
  );

  server.on(
    "/api/functions",
    HTTP_POST,
    handleApiSetFunctions
  );

  server.on(
    "/api/config",
    HTTP_GET,
    handleApiConfig
  );

  server.on(
    "/api/config",
    HTTP_POST,
    handleApiSetConfig
  );

  server.on(
    "/api/hardware",
    HTTP_GET,
    handleApiHardware
  );

  server.on(
    "/api/hardware",
    HTTP_POST,
    handleApiSetHardware
  );

  server.on(
    "/api/restart",
    HTTP_POST,
    handleApiRestart
  );

  server.on(
    "/api/diagnostics",
    HTTP_GET,
    handleApiDiagnostics
  );

  server.on(
    "/api/status",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/relays",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/relay",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/functions",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/config",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/hardware",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/restart",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on(
    "/api/diagnostics",
    HTTP_OPTIONS,
    handleOptions
  );

  server.on("/api/sensors/incidents/cloud",HTTP_GET,handleSensorDiagnosticCloud);
  server.on("/api/sensors/incidents/cloud",HTTP_POST,pairSensorDiagnosticCloud);
  server.on("/api/sensors/incidents/cloud",HTTP_OPTIONS,handleOptions);
  server.on("/api/sensors/incidents",HTTP_GET,handleSensorIncidents);
  server.on("/api/sensors/incidents",HTTP_OPTIONS,handleOptions);
  server.begin();

  // ----------------------------------------------------
  // mDNS
  // ----------------------------------------------------

  if (
    WiFi.status() ==
    WL_CONNECTED
  ) {

    if (
      MDNS.begin(
        deviceName
      )
    ) {

      MDNS.addService(
        "http",
        "tcp",
        80
      );

    }
  }

  // ----------------------------------------------------
  // OTA
  // ----------------------------------------------------

  ArduinoOTA.setHostname(
    deviceName
  );

  ArduinoOTA.begin();

}

// ======================================================
// LOOP
// ======================================================

void loop() {
  observeDiagnosticWifi();

  if (restartRequested && millis() - restartRequestedAt >= 750UL) {
    ESP.restart();
  }

  readDHT();
  runAutomations();
  server.handleClient();

  ArduinoOTA.handle();

  if (
    WiFi.status() ==
    WL_CONNECTED
  ) {

    MDNS.update();
  }

  // ----------------------------------------------------
  // WIFI RECONNECT
  // ----------------------------------------------------

  if (
    WiFi.status() !=
      WL_CONNECTED &&
    millis() -
      lastWiFiAttempt >
      30000
  ) {

    lastWiFiAttempt =
      millis();

    WiFi.disconnect();

    WiFi.begin(
      ssid,
      password
    );
  }

  timeSynced = cloudUtcEpoch() >= 1700000000;

  // ----------------------------------------------------
  // SENSOR
  // ----------------------------------------------------

  readDHT();

  // ----------------------------------------------------
  // AUTOMATION
  // ----------------------------------------------------

  runAutomations();

  runCloudTelemetry();
  runSensorDiagnosticCloud();

  delay(20);
}
