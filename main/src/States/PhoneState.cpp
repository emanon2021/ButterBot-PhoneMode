#include "PhoneState.h"
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <algorithm>
#include <esp_timer.h>
#include <esp_camera.h>
#include <img_converters.h>
#include <Core/Application.h>
#include <Devices/Camera.h>
#include <Services/Audio/Audio.h>
#include <Services/Audio/AACAudioGenerator.h>
#include <Services/Audio/FileAudioSource.h>
#include <Util/ServiceLocator.h>
#include "BBStateMachine.h"
#include "IdleState.h"
#include "Battery/Battery.h"
#include "Services/Com.h"
#include "Services/Settings.h"
#include "Services/LEDModuleControl.h"
#include "Audio/SpeechAudioGen.h"
#include "Audio/SpeechAudioSource.h"
#include "Audio/SpeechGen.h"
#include "Util/TextSanitize.h"
#include "PhoneMode/PhoneNet.h"
#include "PhoneMode/PhoneServer.h"
#include "Routines/JokeRoutine.h"
#include "Routines/FactRoutine.h"
#include "Routines/PassTheButterRoutine.h"
#include "Routines/DanceRoutine.h"

DEFINE_LOG(PhoneState)

static uint64_t nowMs(){
	return (uint64_t) (esp_timer_get_time() / 1000);
}

PhoneState::PhoneState(BBStateMachine* sm) : State(sm){
	Active = true;
	const Application* app = Application::getApp();

	stopMotors();

	if(LEDModuleControl* leds = app->getService<LEDModuleControl>()){
		leds->turnLedOff();
	}

	if(BaseBoard* baseBoard = app->getService<BaseBoard>()){
		sm->bindState(baseBoard->onProximityChange, this, &PhoneState::onProximityChange);
		sm->bindState(baseBoard->onProximityReading, this, &PhoneState::onProximityReading);
	}

	if(Com* com = app->getService<Com>()){
		sm->bindState(com->OnCommand, this, &PhoneState::onCommand);
	}

	// Bigger picture than the controller gets: 320x240 instead of 128x128.
	if(Camera* cam = app->getDevice<Camera>()){
		cam->setRes(FRAMESIZE_QVGA);
		cameraOk = cam->init() == ESP_OK;
		if(!cameraOk){
			CMF_LOG(PhoneState, LogLevel::Warning, "QVGA camera init failed, falling back to 128x128");
			cam->setRes(FRAMESIZE_128X128);
			cameraOk = cam->init() == ESP_OK;
		}
	}

	net = new PhoneNet();
	net->begin();
	lastNetStatus = (uint8_t) net->getStatus();

	server = new PhoneServer(net->getStatus() == PhoneNet::Status::SetupHotspot);
	server->setSetupInfo(net->getNearby(), net->getFailReason());

	if(net->getStatus() == PhoneNet::Status::SetupHotspot){
		speak("Phone mode. I need Wi-Fi. On your phone, join the Wi-Fi called Butter Bot Setup.");
	}else{
		speak("Phone mode. Joining Wi-Fi.");
	}
}

PhoneState::~PhoneState(){
	Active = false;
	stopMotors();

	delete server;
	server = nullptr;

	delete net;
	net = nullptr;

	// Put the camera back the way the rest of the firmware expects it.
	if(Camera* cam = Application::getApp()->getDevice<Camera>()){
		cam->releaseFrame();
		cam->setRes(FRAMESIZE_128X128);
		cam->init();
	}

	speak("Phone mode off.");
}

void PhoneState::tick(float deltaTime){
	if(sm->isTransitionPending() || net == nullptr || server == nullptr){
		return;
	}

	handleNetwork();
	handleActions();

	// Routines (joke, dance, ...) take over the motors and speaker until they finish.
	if(Routine* routine = sm->getActiveRoutine()){
		if(routine->tick(deltaTime) == Routine::TickingState::Done){
			sm->endRoutine();
			stopMotors();
		}
		updateStatus();
		return;
	}

	handleDrive();
	handleCamera();
	updateStatus();
}

void PhoneState::handleNetwork(){
	net->poll();

	const auto status = net->getStatus();
	if((uint8_t) status == lastNetStatus){
		std::string ssid, pass;
		if(server->takeNewWifi(ssid, pass)){
			PhoneNet::saveCredentials(ssid, pass);
			speak("Got it. Joining " + sanitizeToAscii(ssid) + ".");
			server->setSetupMode(false);
			net->begin();
			lastNetStatus = (uint8_t) net->getStatus();
		}
		return;
	}

	lastNetStatus = (uint8_t) status;

	if(status == PhoneNet::Status::Connected){
		server->setSetupMode(false);
		speak("Phone mode is on. Open " + spokenIP(net->getIP()) + " in Chrome.");
	}else if(status == PhoneNet::Status::SetupHotspot){
		server->setSetupMode(true);
		const std::string why = net->getFailReason();
		server->setSetupInfo(net->getNearby(), why);
		speak((why.empty() ? std::string("I could not join the Wi-Fi.") : why) + " On your phone, join the Wi-Fi called Butter Bot Setup.");
	}
}

void PhoneState::handleCamera(){
	if(server->takeSnapRequest()){
		takeSnapshot();
	}

	if(!cameraOk || !server->isWatched()){
		lastWatched = false;
		return;
	}

	if(!lastWatched){
		lastWatched = true;
		if(!announcedViewer){
			announcedViewer = true;
			speak("I see you.");
		}
	}

	const uint64_t now = nowMs();
	if(now - lastFrameMs < FrameIntervalMs){
		return;
	}
	lastFrameMs = now;

	Camera* cam = Application::getApp()->getDevice<Camera>();
	if(cam == nullptr || !cam->isInited()){
		return;
	}

	camera_fb_t* fb = cam->getFrame();
	if(fb == nullptr || fb->buf == nullptr || fb->len == 0){
		cam->releaseFrame();
		return;
	}

	uint8_t* jpg = nullptr;
	size_t jpgLen = 0;
	const bool ok = frame2jpg(fb, JpegQuality, &jpg, &jpgLen);
	cam->releaseFrame();

	if(ok && jpg != nullptr){
		server->putFrame(jpg, jpgLen);
	}
	if(jpg != nullptr){
		free(jpg);
	}
}

void PhoneState::takeSnapshot(){
	// A sharper still photo: switch the camera to 640x480 for one picture, then back to video size.
	Camera* cam = Application::getApp()->getDevice<Camera>();
	if(cam == nullptr){
		server->putSnapshot(nullptr, 0);
		return;
	}

	stopMotors();
	cam->releaseFrame();

	const framesize_t videoRes = cam->getRes();
	cam->setRes(FRAMESIZE_VGA);
	if(cam->init() != ESP_OK){
		// Sensor can't do 640x480: take the photo at video size instead, but at high quality
		cam->setRes(videoRes);
		cam->init();
	}

	// Let auto-exposure settle on the new size before keeping a frame
	for(int i = 0; i < 4; i++){
		if(cam->getFrame() != nullptr){
			cam->releaseFrame();
		}
	}

	uint8_t* jpg = nullptr;
	size_t jpgLen = 0;
	camera_fb_t* fb = cam->getFrame();
	if(fb != nullptr && fb->buf != nullptr && fb->len > 0){
		frame2jpg(fb, 85, &jpg, &jpgLen);
	}
	cam->releaseFrame();

	server->putSnapshot(jpg, jpgLen);
	if(jpg != nullptr){
		free(jpg);
	}

	cam->setRes(videoRes);
	cameraOk = cam->init() == ESP_OK;

	if(AACAudioGenerator* aac = Application::getApp()->getService<AACAudioGenerator>()){
		if(Audio* audio = Application::getApp()->getService<Audio>(); audio != nullptr && !audio->isPlaying()){
			audio->play(aac, std::make_unique<FileAudioSource>("/spiffs/listen/lasers2/laser1.aac"));
		}
	}
}

void PhoneState::handleDrive(){
	int8_t x = 0, y = 0;
	server->getDrive(x, y); // Returns 0,0 if the phone went quiet for 0.4 s

	const uint64_t now = nowMs();

	if(const Battery* battery = Application::getApp()->getService<Battery>()){
		if(battery->getChargingState() != ChargingState::Unplugged){
			stopMotors();
			return;
		}
	}

	// Arcade mixing: y = forward/back, x = turn
	float left = (float) y + (float) x;
	float right = (float) y - (float) x;
	const float biggest = std::max(std::fabs(left), std::fabs(right));
	if(biggest > 100.0f){
		left = left * 100.0f / biggest;
		right = right * 100.0f / biggest;
	}

	// Small dead zone so a resting thumb doesn't creep
	if(std::fabs(left) < 8.0f) left = 0;
	if(std::fabs(right) < 8.0f) right = 0;

	// Safety: no driving forward toward a table edge or into something. Turning in place and backing up still work.
	const bool forward = (left + right) > 0.0f;
	const bool blocked = now < edgeUntilMs || now < obstacleUntilMs;
	if(forward && blocked){
		const bool spinning = (left > 0) != (right > 0);
		if(!spinning){
			left = 0;
			right = 0;
		}
	}

	// While driving forward, keep asking the sensors (they also report changes on their own).
	if(forward && now - lastProxRequestMs > 250){
		lastProxRequestMs = now;
		if(BaseBoard* baseBoard = Application::getApp()->getService<BaseBoard>()){
			baseBoard->requestProximityState();
		}
	}

	const int8_t l = (int8_t) left;
	const int8_t r = (int8_t) right;
	if(l == lastLeft && r == lastRight){
		return;
	}
	lastLeft = l;
	lastRight = r;

	if(BaseBoard* baseBoard = Application::getApp()->getService<BaseBoard>()){
		baseBoard->setMotors(l, r);
	}
}

void PhoneState::handleActions(){
	std::string text;
	if(server->takeSayText(text)){
		const std::string clean = sanitizeToAscii(text);
		if(!clean.empty()){
			speak(clean);
		}
	}

	const PhoneServer::Action action = server->takeAction();
	if(action == PhoneServer::Action::None){
		return;
	}

	if(action == PhoneServer::Action::Exit){
		sm->transitionTo<IdleState>();
		return;
	}

	if(action == PhoneServer::Action::Stop){
		if(sm->getActiveRoutine() != nullptr){
			sm->endRoutine();
		}
		if(Audio* audio = Application::getApp()->getService<Audio>()){
			audio->stop();
		}
		stopMotors();
		return;
	}

	if(action == PhoneServer::Action::Sound){
		const Application* app = Application::getApp();
		Audio* audio = app->getService<Audio>();
		AACAudioGenerator* aac = app->getService<AACAudioGenerator>();
		if(audio != nullptr && aac != nullptr && !audio->isPlaying()){
			static constexpr const char* Sounds[] = {
				"/spiffs/listen/lasers1/phaseJump1.aac",
				"/spiffs/listen/lasers1/phaserDown1.aac",
				"/spiffs/listen/lasers2/laser1.aac",
				"/spiffs/listen/lasers2/laser5.aac",
				"/spiffs/listen/robot/robot_1.aac",
				"/spiffs/listen/robot/robot_2.aac",
				"/spiffs/listen/robot/robot_3.aac",
				"/spiffs/listen/robot/robot_4.aac",
			};
			audio->play(aac, std::make_unique<FileAudioSource>(Sounds[rand() % std::size(Sounds)]));
		}
		return;
	}

	if(sm->getActiveRoutine() != nullptr){
		return; // One at a time
	}

	stopMotors();

	switch(action){
		case PhoneServer::Action::Joke:       sm->startRoutine(&makeRoutine<JokeRoutine>); break;
		case PhoneServer::Action::Fact:       sm->startRoutine(&makeRoutine<FactRoutine>); break;
		case PhoneServer::Action::PassButter: sm->startRoutine(&makeRoutine<PassTheButterRoutine>); break;
		case PhoneServer::Action::Dance:      sm->startRoutine(&makeRoutine<DanceRoutine>); break;
		default: break;
	}
}

void PhoneState::updateStatus(){
	const uint64_t now = nowMs();
	if(now - lastStatusMs < 500){
		return;
	}
	lastStatusMs = now;

	std::string main;
	switch(net->getStatus()){
		case PhoneNet::Status::Connected:    main = "Online " + net->getIP(); break;
		case PhoneNet::Status::Connecting:   main = "Joining Wi-Fi..."; break;
		case PhoneNet::Status::SetupHotspot: main = "Setup hotspot"; break;
		default:                             main = "Wi-Fi off"; break;
	}

	std::string warn;
	if(const Battery* battery = Application::getApp()->getService<Battery>()){
		if(battery->getChargingState() != ChargingState::Unplugged){
			warn = "Charging - unplug to drive";
		}
	}
	if(warn.empty() && now < edgeUntilMs) warn = "Edge! Back up";
	if(warn.empty() && now < obstacleUntilMs) warn = "Something in front";
	if(warn.empty() && sm->getActiveRoutine() != nullptr) warn = "Busy...";
	if(!cameraOk) main += " (camera off)";

	server->setStatusText(main + "|" + warn);
}

void PhoneState::stopMotors(){
	lastLeft = 0;
	lastRight = 0;
	if(BaseBoard* baseBoard = Application::getApp()->getService<BaseBoard>()){
		baseBoard->stopMotors();
	}
}

void PhoneState::speak(const std::string& text){
	Audio* audio = Application::getApp()->getService<Audio>();
	if(audio == nullptr || !ServiceLocator::SpeechAudioGenInstance || !ServiceLocator::SpeechGenInstance || text.empty()){
		return;
	}

	auto source = std::make_unique<SpeechAudioSource>(SpeechGen::InputType::Text, text);
	audio->play(ServiceLocator::SpeechAudioGenInstance.get(), std::move(source));
}

std::string PhoneState::spokenIP(const std::string& ip){
	// "192.168.1.23" -> "1 9 2 dot 1 6 8 dot 1 dot 2 3" so the speech engine reads it digit by digit
	std::string out;
	for(char c : ip){
		if(c == '.'){
			out += " dot ";
		}else{
			if(!out.empty() && out.back() != ' ') out += ' ';
			out += c;
		}
	}
	return out;
}

void PhoneState::onProximityChange(ProxSensor sensor, bool state){
	if(!ServiceLocator::SettingsInstance){
		return;
	}
	const SettingsStruct settings = ServiceLocator::SettingsInstance->get();

	if(sensor == ProxSensor::Bottom && !state && settings.bottomSensor != BottomSensorMode::Off){
		edgeUntilMs = nowMs() + BlockHoldMs;
		stopMotors();
	}else if(sensor == ProxSensor::Front && state && settings.frontSensor == FrontSensorMode::On){
		obstacleUntilMs = nowMs() + BlockHoldMs;
		stopMotors();
	}
}

void PhoneState::onProximityReading(ProxState front, ProxState bottom){
	if(!ServiceLocator::SettingsInstance){
		return;
	}
	const SettingsStruct settings = ServiceLocator::SettingsInstance->get();

	if(bottom == ProxState::Uncovered && settings.bottomSensor != BottomSensorMode::Off){
		edgeUntilMs = nowMs() + BlockHoldMs;
	}
	if(front == ProxState::Covered && settings.frontSensor == FrontSensorMode::On){
		obstacleUntilMs = nowMs() + BlockHoldMs;
	}
}

void PhoneState::onCommand(Ctrl::Command cmd){
	// The real controller wants him back: hand over by going to idle first.
	if(cmd == Ctrl::Command::EnterRC){
		sm->transitionTo<IdleState>();
	}
}
