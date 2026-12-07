#ifndef BUTTERBOT_FIRMWARE_PHONENET_H
#define BUTTERBOT_FIRMWARE_PHONENET_H

#include <atomic>
#include <cstdint>
#include <string>
#include <mutex>
#include <vector>
#include <esp_event.h>
#include <esp_netif.h>

/**
 * Phone Mode networking.
 *
 * Joins the saved Wi-Fi network (the trailer's Starlink router) as a normal client with DHCP.
 * If no network is saved, or joining fails, it opens its own open hotspot "ButterBot-Setup"
 * at 192.168.4.1 so the network name and password can be typed in from a phone.
 *
 * Mirrors the setup/teardown order of CMF's WiFi class so RC mode still works afterwards.
 * All calls are made from the state machine thread; the event handlers only touch atomics.
 */
class PhoneNet {
public:
	enum class Status : uint8_t { Off, Connecting, Connected, SetupHotspot };

	PhoneNet();
	~PhoneNet();

	/** Starts joining the saved network, or the setup hotspot if none is saved. */
	void begin();

	/** Call every tick. Handles timeouts and falls back to the setup hotspot. */
	void poll();

	Status getStatus() const { return status; }

	/** IP address as text, e.g. "192.168.1.23". Empty if not connected. */
	std::string getIP() const;

	/** Saved credentials live in their own NVS namespace, separate from the stock settings. */
	static bool loadCredentials(std::string& ssid, std::string& pass);
	static void saveCredentials(const std::string& ssid, const std::string& pass);
	static void forgetCredentials();

	static constexpr const char* SetupSSID = "ButterBot-Setup";

	/** Wi-Fi names Butter Bot could see when the setup hotspot opened (2.4 GHz only - that's all he can use). */
	std::vector<std::string> getNearby();

	/** Why the last join attempt failed, in plain words. Empty if there was no failed attempt. */
	std::string getFailReason() const;

private:
	void startStation(const std::string& ssid, const std::string& pass);
	void startSetupHotspot();
	void stopWifi();

	static void onEvent(void* arg, esp_event_base_t base, int32_t id, void* data);

	Status status = Status::Off;
	esp_netif_t* netif = nullptr;
	bool wifiStarted = false;
	bool ownsEventLoop = false;
	esp_event_handler_instance_t wifiHandler = nullptr;
	esp_event_handler_instance_t ipHandler = nullptr;

	std::atomic<bool> gotIP{ false };
	std::atomic<uint32_t> ipAddr{ 0 };
	std::atomic<uint32_t> disconnects{ 0 };
	std::atomic<uint8_t> lastReason{ 0 };
	bool triedStation = false;

	std::mutex nearbyMutex;
	std::vector<std::string> nearby;
	void scanNearby();

	uint64_t connectStartMs = 0;
	uint32_t lastDisconnectCount = 0;
	uint64_t lastRetryMs = 0;

	static constexpr uint64_t ConnectTimeoutMs = 45000;
	static constexpr uint64_t RetryIntervalMs = 3000;
	static constexpr const char* NVSNamespace = "phonemode";
};

#endif //BUTTERBOT_FIRMWARE_PHONENET_H
