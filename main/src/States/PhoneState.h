#ifndef BUTTERBOT_FIRMWARE_PHONESTATE_H
#define BUTTERBOT_FIRMWARE_PHONESTATE_H

#include <cstdint>
#include <string>
#include <CtrlData.h>
#include "State.h"
#include "Services/BaseBoard.h"

/**
 * Phone Mode: watch Butter Bot's camera and drive him from a phone's web browser.
 *
 * Turn on/off: hold the power button 1-2.5 seconds and let go (a quick tap still starts
 * listening, and holding 3+ seconds still powers off, same as stock).
 *
 * He joins the saved Wi-Fi and says his address; open it in Chrome on a phone on the same Wi-Fi.
 * With no saved Wi-Fi he opens the "ButterBot-Setup" hotspot instead (page at 192.168.4.1).
 */
class PhoneState : public State {
public:
	explicit PhoneState(BBStateMachine* sm);
	~PhoneState() override;

	void tick(float deltaTime) override;
	int64_t getDynamicTickInterval() const override { return 33; }

	/** True while Phone Mode is the active state (read by the power button handler). */
	inline static bool Active = false;

private:
	class PhoneNet* net = nullptr;
	class PhoneServer* server = nullptr;

	uint8_t lastNetStatus = 0;
	bool cameraOk = false;
	bool announcedViewer = false;
	bool lastWatched = false;

	uint64_t lastFrameMs = 0;
	uint64_t lastStatusMs = 0;
	uint64_t edgeUntilMs = 0;     // Forward driving blocked until this time (table edge seen)
	uint64_t obstacleUntilMs = 0; // Forward driving blocked until this time (something in front)
	uint64_t lastProxRequestMs = 0;
	uint64_t backUpUntilMs = 0;   // Reversing away from a table edge until this time
	int8_t lastLeft = 0;
	int8_t lastRight = 0;

	static constexpr uint64_t FrameIntervalMs = 66;  // ~15 fps target, the encoder sets the real pace
	static constexpr uint64_t BlockHoldMs = 1500;
	static constexpr uint64_t BackUpMs = 400;
	static constexpr uint8_t JpegQuality = 35;

	void handleNetwork();
	void handleCamera();
	void takeSnapshot();
	void handleDrive();
	void handleActions();
	void updateStatus();

	void stopMotors();
	void speak(const std::string& text);
	static std::string spokenIP(const std::string& ip);

	void tuneSensor(int quality);
	void onProximityChange(ProxSensor sensor, bool state);
	void onProximityReading(ProxState front, ProxState bottom);
	void onCommand(Ctrl::Command cmd);
};

#endif //BUTTERBOT_FIRMWARE_PHONESTATE_H
