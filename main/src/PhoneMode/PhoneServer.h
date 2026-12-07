#ifndef BUTTERBOT_FIRMWARE_PHONESERVER_H
#define BUTTERBOT_FIRMWARE_PHONESERVER_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <esp_http_server.h>

/**
 * Small web server for Phone Mode.
 *
 * Runs on its own (httpd) task. Request handlers never touch the robot directly: they only
 * leave values in this object (latest drive command, queued action, text to say, new Wi-Fi
 * login), and PhoneState picks them up on the state machine thread. Camera frames go the other
 * way: PhoneState drops the newest JPEG in here and /frame.jpg hands it out.
 */
class PhoneServer {
public:
	enum class Action : uint8_t {
		None, Joke, Fact, PassButter, Dance, Sound, Stop, Exit
	};

	explicit PhoneServer(bool setupMode);
	~PhoneServer();

	bool isRunning() const { return server != nullptr; }

	// ---- Robot -> phone ----
	/** Copies a new camera JPEG in for the phone to fetch. */
	void putFrame(const uint8_t* jpg, size_t len);
	/** True if the phone asked for a frame in the last few seconds (so we only use the camera when watched). */
	bool isWatched() const;
	void setStatusText(const std::string& text);
	/** True once when the phone asked for a snapshot (a sharper still photo). */
	bool takeSnapRequest(){ return snapRequested.exchange(false); }
	/** Hands over the finished snapshot (or len 0 if it failed) to the waiting phone. */
	void putSnapshot(const uint8_t* jpg, size_t len);

	// ---- Phone -> robot ----
	/** Latest joystick values in [-100, 100]. Returns false if the phone stopped sending (dead-man switch). */
	bool getDrive(int8_t& x, int8_t& y) const;
	Action takeAction();
	bool takeSayText(std::string& out);
	bool takeNewWifi(std::string& ssid, std::string& pass);

	void setSetupMode(bool setup){ setupMode = setup; }
	/** Wi-Fi names to offer as tap-to-pick buttons, and a line explaining the last failure. */
	void setSetupInfo(const std::vector<std::string>& names, const std::string& message);

private:
	httpd_handle_t server = nullptr;
	std::atomic<bool> setupMode;

	std::mutex frameMutex;
	uint8_t* frameBuf = nullptr;
	size_t frameLen = 0;
	uint32_t frameId = 0;
	std::atomic<uint64_t> lastFrameRequestMs{ 0 };

	uint8_t* snapBuf = nullptr;
	size_t snapLen = 0;
	std::atomic<uint32_t> snapId{ 0 };
	std::atomic<bool> snapRequested{ false };

	std::atomic<int8_t> driveX{ 0 };
	std::atomic<int8_t> driveY{ 0 };
	std::atomic<uint64_t> lastDriveMs{ 0 };

	std::atomic<uint8_t> pendingAction{ 0 };

	std::mutex textMutex;
	std::string sayText;
	bool sayPending = false;
	std::string newSSID;
	std::string newPass;
	bool wifiPending = false;
	std::string statusText;
	std::vector<std::string> setupNames;
	std::string setupMessage;
	static esp_err_t sendSetupPage(httpd_req_t* req, PhoneServer* s);

	static constexpr size_t MaxFrameSize = 48 * 1024;
	static constexpr size_t MaxSnapSize = 256 * 1024;
	static constexpr uint32_t SnapWaitMs = 6000;
	static constexpr uint64_t DriveTimeoutMs = 400;
	static constexpr uint64_t WatchTimeoutMs = 3000;

	static esp_err_t handleRoot(httpd_req_t* req);
	static esp_err_t handleFrame(httpd_req_t* req);
	static esp_err_t handleDrive(httpd_req_t* req);
	static esp_err_t handleAction(httpd_req_t* req);
	static esp_err_t handleSay(httpd_req_t* req);
	static esp_err_t handleWifi(httpd_req_t* req);
	static esp_err_t handleStatus(httpd_req_t* req);
	static esp_err_t handleSnap(httpd_req_t* req);

	static PhoneServer* self(httpd_req_t* req){ return static_cast<PhoneServer*>(req->user_ctx); }
	static bool readBody(httpd_req_t* req, std::string& out, size_t maxLen);
	static std::string formValue(const std::string& body, const char* key);
};

#endif //BUTTERBOT_FIRMWARE_PHONESERVER_H
