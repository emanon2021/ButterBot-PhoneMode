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

	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
	ESP_ERROR_CHECK(esp_wifi_start());
	esp_wifi_set_ps(WIFI_PS_NONE); // Smoother video and driving
	wifiStarted = true;

	gotIP = false;
	ipAddr = 0;
	lastDisconnectCount = disconnects;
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

	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
	ESP_ERROR_CHECK(esp_wifi_start());
	wifiStarted = true;

	gotIP = false;
	ipAddr = 0;
	status = Status::SetupHotspot;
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
	}else if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP){
		const auto* ev = static_cast<ip_event_got_ip_t*>(data);
		self->ipAddr = ev->ip_info.ip.addr;
		self->gotIP = true;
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
