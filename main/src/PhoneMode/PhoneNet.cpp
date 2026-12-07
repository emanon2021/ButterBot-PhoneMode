#include "PhoneNet.h"
#include <cstdio>
#include <cstring>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <esp_log.h>
#include <nvs.h>

static const char* TAG = "PhoneNet";

static uint64_t nowMs(){
	return (uint64_t) (esp_timer_get_time() / 1000);
}

PhoneNet::PhoneNet(){
	const esp_err_t err = esp_event_loop_create_default();
	ownsEventLoop = (err == ESP_OK);
	if(err != ESP_OK && err != ESP_ERR_INVALID_STATE){
		ESP_LOGE(TAG, "Event loop create failed: %s", esp_err_to_name(err));
	}

	esp_netif_init();

	esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &PhoneNet::onEvent, this, &wifiHandler);
	esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &PhoneNet::onEvent, this, &ipHandler);
}

PhoneNet::~PhoneNet(){
	stopWifi();

	if(wifiHandler != nullptr){
		esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifiHandler);
		wifiHandler = nullptr;
	}
	if(ipHandler != nullptr){
		esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ipHandler);
		ipHandler = nullptr;
	}

	// Same teardown as CMF's WiFi destructor, so RC mode can create its own loop later.
	esp_netif_deinit();
	if(ownsEventLoop){
		esp_event_loop_delete_default();
	}
}

void PhoneNet::begin(){
	std::string ssid, pass;
	if(loadCredentials(ssid, pass)){
		startStation(ssid, pass);
	}else{
		startSetupHotspot();
	}
}

void PhoneNet::poll(){
	if(status == Status::Connecting){
		if(gotIP){
			status = Status::Connected;
			return;
		}

		if(nowMs() - connectStartMs > ConnectTimeoutMs){
			ESP_LOGW(TAG, "Could not join saved Wi-Fi, opening setup hotspot");
			startSetupHotspot();
			return;
		}

		const uint32_t d = disconnects;
		if(d != lastDisconnectCount && nowMs() - lastRetryMs > RetryIntervalMs){
			lastDisconnectCount = d;
			lastRetryMs = nowMs();
			esp_wifi_connect();
		}
		return;
	}

	if(status == Status::Connected){
		if(!gotIP){
			// Lost the network: keep trying to get back on it.
			status = Status::Connecting;
			connectStartMs = nowMs();
			lastRetryMs = nowMs();
			esp_wifi_connect();
		}
	}
}

std::string PhoneNet::getIP() const{
	uint32_t addr = 0;
	if(status == Status::Connected){
		addr = ipAddr;
	}else if(status == Status::SetupHotspot){
		return "192.168.4.1";
	}

	if(addr == 0){
		return "";
	}

	char buf[16];
	snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (unsigned) (addr & 0xFF), (unsigned) ((addr >> 8) & 0xFF),
			 (unsigned) ((addr >> 16) & 0xFF), (unsigned) ((addr >> 24) & 0xFF));
	return buf;
}

void PhoneNet::startStation(const std::string& ssid, const std::string& pass){
	stopWifi();

	netif = esp_netif_create_default_wifi_sta();
	esp_netif_set_hostname(netif, "butterbot");

	const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	ESP_ERROR_CHECK(esp_wifi_init(&cfg));
	esp_wifi_set_storage(WIFI_STORAGE_RAM);

	wifi_config_t sta = {};
	strncpy((char*) sta.sta.ssid, ssid.c_str(), sizeof(sta.sta.ssid) - 1);
	strncpy((char*) sta.sta.password, pass.c_str(), sizeof(sta.sta.password) - 1);
	sta.sta.threshold.authmode = pass.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
	sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
	sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
	sta.sta.pmf_cfg.capable = true;          // newer routers (WPA3 / mixed mode)
	sta.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
	ESP_ERROR_CHECK(esp_wifi_start());
	esp_wifi_set_ps(WIFI_PS_NONE); // Smoother video and driving
	wifiStarted = true;

	gotIP = false;
	ipAddr = 0;
	lastDisconnectCount = disconnects;
	lastReason = 0;
	triedStation = true;
	connectStartMs = nowMs();
	lastRetryMs = nowMs();
	status = Status::Connecting;

	esp_wifi_connect();
}

void PhoneNet::startSetupHotspot(){
	stopWifi();

	netif = esp_netif_create_default_wifi_ap(); // 192.168.4.1 with DHCP server

	const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	ESP_ERROR_CHECK(esp_wifi_init(&cfg));
	esp_wifi_set_storage(WIFI_STORAGE_RAM);

	wifi_config_t ap = {};
	strncpy((char*) ap.ap.ssid, SetupSSID, sizeof(ap.ap.ssid) - 1);
	ap.ap.ssid_len = strlen(SetupSSID);
	ap.ap.channel = 1;
	ap.ap.authmode = WIFI_AUTH_OPEN;
	ap.ap.max_connection = 2;

	// AP + station mode so he can also look around for Wi-Fi networks to list on the setup page.
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
	ESP_ERROR_CHECK(esp_wifi_start());
	wifiStarted = true;

	scanNearby();

	gotIP = false;
	ipAddr = 0;
	status = Status::SetupHotspot;
}

void PhoneNet::scanNearby(){
	wifi_scan_config_t scan = {};
	scan.show_hidden = false;
	if(esp_wifi_scan_start(&scan, true) != ESP_OK){
		ESP_LOGW(TAG, "Wi-Fi scan failed");
		return;
	}

	uint16_t count = 20;
	wifi_ap_record_t records[20];
	if(esp_wifi_scan_get_ap_records(&count, records) != ESP_OK){
		return;
	}

	std::vector<std::string> found;
	for(uint16_t i = 0; i < count; i++){
		std::string name((const char*) records[i].ssid);
		if(name.empty() || name == SetupSSID){
			continue;
		}
		bool dup = false;
		for(const auto& f : found){
			if(f == name){ dup = true; break; }
		}
		if(!dup){
			found.push_back(name);
			printf("[phone] sees Wi-Fi: %s (signal %d)\n", name.c_str(), records[i].rssi);
		}
	}

	std::lock_guard lock(nearbyMutex);
	nearby = std::move(found);
}

std::vector<std::string> PhoneNet::getNearby(){
	std::lock_guard lock(nearbyMutex);
	return nearby;
}

std::string PhoneNet::getFailReason() const{
	if(!triedStation){
		return "";
	}
	switch(lastReason.load()){
		case 0:
			return "";
		case WIFI_REASON_NO_AP_FOUND:
		case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
		case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
		case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
			return "I could not find that Wi-Fi. Check the name, and make sure it is 2.4 gigahertz.";
		case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
		case WIFI_REASON_HANDSHAKE_TIMEOUT:
		case WIFI_REASON_AUTH_FAIL:
		case WIFI_REASON_MIC_FAILURE:
		case WIFI_REASON_802_1X_AUTH_FAILED:
			return "The Wi-Fi password did not work.";
		default:
			return "I found the Wi-Fi but it would not let me on.";
	}
}

void PhoneNet::stopWifi(){
	if(wifiStarted){
		if(status == Status::Connecting || status == Status::Connected){
			esp_wifi_disconnect();
		}
		esp_wifi_stop();
		esp_wifi_deinit();
		wifiStarted = false;
	}

	if(netif != nullptr){
		esp_netif_destroy_default_wifi(netif);
		netif = nullptr;
	}

	status = Status::Off;
}

void PhoneNet::onEvent(void* arg, esp_event_base_t base, int32_t id, void* data){
	auto* self = static_cast<PhoneNet*>(arg);
	if(self == nullptr){
		return;
	}

	if(base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED){
		self->gotIP = false;
		self->disconnects++;
		if(data != nullptr){
			const auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
			self->lastReason = ev->reason;
			printf("[phone] Wi-Fi join failed, reason %d\n", (int) ev->reason);
		}
	}else if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP){
		const auto* ev = static_cast<ip_event_got_ip_t*>(data);
		self->ipAddr = ev->ip_info.ip.addr;
		self->gotIP = true;
		printf("[phone] joined Wi-Fi, address " IPSTR "\n", IP2STR(&ev->ip_info.ip));
	}
}

bool PhoneNet::loadCredentials(std::string& ssid, std::string& pass){
	nvs_handle_t h;
	if(nvs_open(NVSNamespace, NVS_READONLY, &h) != ESP_OK){
		return false;
	}

	char s[33] = {};
	char p[65] = {};
	size_t sl = sizeof(s);
	size_t pl = sizeof(p);
	const bool ok = nvs_get_str(h, "ssid", s, &sl) == ESP_OK && s[0] != 0;
	if(nvs_get_str(h, "pass", p, &pl) != ESP_OK){
		p[0] = 0;
	}
	nvs_close(h);

	if(!ok){
		return false;
	}

	ssid = s;
	pass = p;
	return true;
}

void PhoneNet::saveCredentials(const std::string& ssid, const std::string& pass){
	nvs_handle_t h;
	if(nvs_open(NVSNamespace, NVS_READWRITE, &h) != ESP_OK){
		return;
	}
	nvs_set_str(h, "ssid", ssid.substr(0, 32).c_str());
	nvs_set_str(h, "pass", pass.substr(0, 64).c_str());
	nvs_commit(h);
	nvs_close(h);
}

void PhoneNet::forgetCredentials(){
	nvs_handle_t h;
	if(nvs_open(NVSNamespace, NVS_READWRITE, &h) != ESP_OK){
		return;
	}
	nvs_erase_all(h);
	nvs_commit(h);
	nvs_close(h);
}
