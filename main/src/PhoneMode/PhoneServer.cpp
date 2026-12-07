#include "PhoneServer.h"
#include "PhonePage.h"
#include <cstdlib>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char* TAG = "PhoneServer";

static uint64_t nowMs(){
	return (uint64_t) (esp_timer_get_time() / 1000);
}

PhoneServer::PhoneServer(bool setup) : setupMode(setup){
	frameBuf = static_cast<uint8_t*>(heap_caps_malloc(MaxFrameSize, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM));
	if(frameBuf == nullptr){
		ESP_LOGE(TAG, "No memory for frame buffer");
	}
	snapBuf = static_cast<uint8_t*>(heap_caps_malloc(MaxSnapSize, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM));

	httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
	cfg.server_port = 80;
	cfg.ctrl_port = 32769;
	cfg.max_open_sockets = 4; // LWIP_MAX_SOCKETS is 5 to save fast memory (needs open + 3)
	cfg.max_uri_handlers = 12;
	cfg.stack_size = 6144;
	cfg.lru_purge_enable = true;
	cfg.recv_wait_timeout = 3;
	cfg.send_wait_timeout = 3;

	if(httpd_start(&server, &cfg) != ESP_OK){
		ESP_LOGE(TAG, "Web server failed to start");
		server = nullptr;
		return;
	}

	const httpd_uri_t uris[] = {
		{ .uri = "/",          .method = HTTP_GET,  .handler = handleRoot,   .user_ctx = this },
		{ .uri = "/frame.jpg", .method = HTTP_GET,  .handler = handleFrame,  .user_ctx = this },
		{ .uri = "/drive",     .method = HTTP_GET,  .handler = handleDrive,  .user_ctx = this },
		{ .uri = "/act",       .method = HTTP_GET,  .handler = handleAction, .user_ctx = this },
		{ .uri = "/say",       .method = HTTP_POST, .handler = handleSay,    .user_ctx = this },
		{ .uri = "/wifi",      .method = HTTP_GET,  .handler = handleWifi,   .user_ctx = this },
		{ .uri = "/wifi",      .method = HTTP_POST, .handler = handleWifi,   .user_ctx = this },
		{ .uri = "/status",    .method = HTTP_GET,  .handler = handleStatus, .user_ctx = this },
		{ .uri = "/snap.jpg",  .method = HTTP_GET,  .handler = handleSnap,   .user_ctx = this },
	};

	for(const httpd_uri_t& u : uris){
		httpd_register_uri_handler(server, &u);
	}
}

PhoneServer::~PhoneServer(){
	if(server != nullptr){
		httpd_stop(server);
		server = nullptr;
	}

	if(frameBuf != nullptr){
		heap_caps_free(frameBuf);
		frameBuf = nullptr;
	}

	if(snapBuf != nullptr){
		heap_caps_free(snapBuf);
		snapBuf = nullptr;
	}
}

// ---------------- Robot side ----------------

void PhoneServer::putFrame(const uint8_t* jpg, size_t len){
	if(frameBuf == nullptr || jpg == nullptr || len == 0 || len > MaxFrameSize){
		return;
	}

	std::lock_guard lock(frameMutex);
	memcpy(frameBuf, jpg, len);
	frameLen = len;
	frameId++;
}

void PhoneServer::putSnapshot(const uint8_t* jpg, size_t len){
	{
		std::lock_guard lock(frameMutex);
		if(snapBuf != nullptr && jpg != nullptr && len > 0 && len <= MaxSnapSize){
			memcpy(snapBuf, jpg, len);
			snapLen = len;
		}else{
			snapLen = 0;
		}
	}
	snapId++;
}

bool PhoneServer::isWatched() const{
	return nowMs() - lastFrameRequestMs < WatchTimeoutMs;
}

void PhoneServer::setStatusText(const std::string& text){
	std::lock_guard lock(textMutex);
	statusText = text;
}

bool PhoneServer::getDrive(int8_t& x, int8_t& y) const{
	if(nowMs() - lastDriveMs > DriveTimeoutMs){
		x = 0;
		y = 0;
		return false;
	}

	x = driveX;
	y = driveY;
	return true;
}

PhoneServer::Action PhoneServer::takeAction(){
	return static_cast<Action>(pendingAction.exchange(0));
}

bool PhoneServer::takeSayText(std::string& out){
	std::lock_guard lock(textMutex);
	if(!sayPending){
		return false;
	}
	out = std::move(sayText);
	sayText.clear();
	sayPending = false;
	return true;
}

bool PhoneServer::takeNewWifi(std::string& ssid, std::string& pass){
	std::lock_guard lock(textMutex);
	if(!wifiPending){
		return false;
	}
	ssid = newSSID;
	pass = newPass;
	wifiPending = false;
	return true;
}

void PhoneServer::setSetupInfo(const std::vector<std::string>& names, const std::string& message){
	std::lock_guard lock(textMutex);
	setupNames = names;
	setupMessage = message;
}

static std::string htmlEscape(const std::string& in){
	std::string out;
	for(char c : in){
		switch(c){
			case '&': out += "&amp;"; break;
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			case '"': out += "&quot;"; break;
			case '\'': out += "&#39;"; break;
			default: out += c;
		}
	}
	return out;
}

// ---------------- Web handlers (httpd task) ----------------

esp_err_t PhoneServer::sendSetupPage(httpd_req_t* req, PhoneServer* s){
	std::vector<std::string> names;
	std::string message;
	{
		std::lock_guard lock(s->textMutex);
		names = s->setupNames;
		message = s->setupMessage;
	}

	std::string list;
	if(!names.empty()){
		list = "<p><b>Wi-Fi Butter Bot can see:</b></p>";
		for(const auto& n : names){
			list += "<button type=\"button\" class=\"net\" onclick=\"pick(this)\">" + htmlEscape(n) + "</button>";
		}
		list += "<p>Don't see yours? It may be 5 GHz only - Butter Bot can only use 2.4 GHz.</p>";
	}

	std::string page(PhoneSetupPage);
	const size_t n = page.find("<!--NEARBY-->");
	if(n != std::string::npos) page.replace(n, 13, list);
	const size_t m = page.find("<!--MSG-->");
	if(m != std::string::npos) page.replace(m, 10, message.empty() ? "" : "<p class=\"msg\">" + htmlEscape(message) + "</p>");

	httpd_resp_set_type(req, "text/html");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, page.c_str(), page.size());
}

esp_err_t PhoneServer::handleRoot(httpd_req_t* req){
	PhoneServer* s = self(req);
	httpd_resp_set_type(req, "text/html");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	if(s->setupMode){
		return sendSetupPage(req, s);
	}
	return httpd_resp_send(req, PhoneControlPage, HTTPD_RESP_USE_STRLEN);
}

esp_err_t PhoneServer::handleFrame(httpd_req_t* req){
	PhoneServer* s = self(req);
	s->lastFrameRequestMs = nowMs();

	// Copy out under the lock so a new frame can land while this one is being sent.
	static uint8_t* sendBuf = nullptr;
	if(sendBuf == nullptr){
		sendBuf = static_cast<uint8_t*>(heap_caps_malloc(MaxFrameSize, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM));
	}
	if(sendBuf == nullptr){
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
		return ESP_FAIL;
	}

	size_t len = 0;
	{
		std::lock_guard lock(s->frameMutex);
		len = s->frameLen;
		if(len > 0){
			memcpy(sendBuf, s->frameBuf, len);
		}
	}

	if(len == 0){
		// Camera still warming up
		httpd_resp_set_status(req, "204 No Content");
		return httpd_resp_send(req, nullptr, 0);
	}

	httpd_resp_set_type(req, "image/jpeg");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, reinterpret_cast<const char*>(sendBuf), len);
}

esp_err_t PhoneServer::handleDrive(httpd_req_t* req){
	PhoneServer* s = self(req);

	char query[48] = {};
	char val[8] = {};
	int x = 0, y = 0;
	if(httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK){
		if(httpd_query_key_value(query, "x", val, sizeof(val)) == ESP_OK) x = atoi(val);
		if(httpd_query_key_value(query, "y", val, sizeof(val)) == ESP_OK) y = atoi(val);
	}

	if(x > 100) x = 100;
	if(x < -100) x = -100;
	if(y > 100) y = 100;
	if(y < -100) y = -100;

	s->driveX = (int8_t) x;
	s->driveY = (int8_t) y;
	s->lastDriveMs = nowMs();

	return httpd_resp_send(req, "ok", 2);
}

esp_err_t PhoneServer::handleAction(httpd_req_t* req){
	PhoneServer* s = self(req);

	char query[32] = {};
	char what[12] = {};
	if(httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK){
		httpd_query_key_value(query, "do", what, sizeof(what));
	}

	Action a = Action::None;
	if(!strcmp(what, "joke")) a = Action::Joke;
	else if(!strcmp(what, "fact")) a = Action::Fact;
	else if(!strcmp(what, "butter")) a = Action::PassButter;
	else if(!strcmp(what, "dance")) a = Action::Dance;
	else if(!strcmp(what, "sound")) a = Action::Sound;
	else if(!strcmp(what, "stop")) a = Action::Stop;
	else if(!strcmp(what, "exit")) a = Action::Exit;

	if(a == Action::Stop){
		// Stop wins immediately, even over a queued action
		s->driveX = 0;
		s->driveY = 0;
	}

	if(a != Action::None){
		s->pendingAction = (uint8_t) a;
	}

	return httpd_resp_send(req, "ok", 2);
}

esp_err_t PhoneServer::handleSay(httpd_req_t* req){
	PhoneServer* s = self(req);

	std::string body;
	if(!readBody(req, body, 200)){
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad text");
		return ESP_FAIL;
	}

	{
		std::lock_guard lock(s->textMutex);
		s->sayText = body;
		s->sayPending = true;
	}

	return httpd_resp_send(req, "ok", 2);
}

esp_err_t PhoneServer::handleWifi(httpd_req_t* req){
	PhoneServer* s = self(req);
	httpd_resp_set_type(req, "text/html");

	if(req->method == HTTP_GET){
		return sendSetupPage(req, s);
	}

	std::string body;
	if(!readBody(req, body, 300)){
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
		return ESP_FAIL;
	}

	const std::string ssid = formValue(body, "ssid");
	const std::string pass = formValue(body, "pass");
	if(ssid.empty() || ssid.size() > 32 || pass.size() > 64){
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Wi-Fi name missing or too long");
		return ESP_FAIL;
	}

	{
		std::lock_guard lock(s->textMutex);
		s->newSSID = ssid;
		s->newPass = pass;
		s->wifiPending = true;
	}

	return httpd_resp_send(req, PhoneSavedPage, HTTPD_RESP_USE_STRLEN);
}

esp_err_t PhoneServer::handleStatus(httpd_req_t* req){
	PhoneServer* s = self(req);

	std::string text;
	{
		std::lock_guard lock(s->textMutex);
		text = s->statusText;
	}

	// statusText is "main|warning"; build a tiny JSON by hand (only plain ASCII we wrote ourselves)
	std::string main = text, warn;
	const size_t bar = text.find('|');
	if(bar != std::string::npos){
		main = text.substr(0, bar);
		warn = text.substr(bar + 1);
	}

	std::string json = "{\"text\":\"" + main + "\",\"warn\":\"" + warn + "\"}";
	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, json.c_str(), json.size());
}

esp_err_t PhoneServer::handleSnap(httpd_req_t* req){
	PhoneServer* s = self(req);
	s->lastFrameRequestMs = nowMs();

	// Ask the robot thread for a sharp still, then wait for it here (video pauses meanwhile).
	const uint32_t before = s->snapId;
	s->snapRequested = true;

	const uint64_t deadline = nowMs() + SnapWaitMs;
	while(s->snapId == before && nowMs() < deadline){
		vTaskDelay(pdMS_TO_TICKS(50));
	}

	std::lock_guard lock(s->frameMutex);
	if(s->snapId == before || s->snapLen == 0 || s->snapBuf == nullptr){
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Snapshot failed");
		return ESP_FAIL;
	}

	httpd_resp_set_type(req, "image/jpeg");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, reinterpret_cast<const char*>(s->snapBuf), s->snapLen);
}

bool PhoneServer::readBody(httpd_req_t* req, std::string& out, size_t maxLen){
	if(req->content_len == 0 || req->content_len > maxLen){
		return false;
	}

	out.resize(req->content_len);
	size_t got = 0;
	while(got < req->content_len){
		const int r = httpd_req_recv(req, out.data() + got, req->content_len - got);
		if(r == HTTPD_SOCK_ERR_TIMEOUT){
			continue;
		}
		if(r <= 0){
			return false;
		}
		got += r;
	}
	return true;
}

static int hexVal(char c){
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

std::string PhoneServer::formValue(const std::string& body, const char* key){
	// application/x-www-form-urlencoded: key=value&key2=value2, '+' is space, %XX escapes
	const std::string k = std::string(key) + "=";
	size_t pos = 0;
	while(pos < body.size()){
		size_t end = body.find('&', pos);
		if(end == std::string::npos) end = body.size();

		if(body.compare(pos, k.size(), k) == 0){
			std::string out;
			for(size_t i = pos + k.size(); i < end; i++){
				const char c = body[i];
				if(c == '+'){
					out += ' ';
				}else if(c == '%' && i + 2 < end){
					const int h = hexVal(body[i + 1]);
					const int l = hexVal(body[i + 2]);
					if(h >= 0 && l >= 0){
						out += (char) (h * 16 + l);
						i += 2;
					}else{
						out += c;
					}
				}else{
					out += c;
				}
			}
			return out;
		}

		pos = end + 1;
	}
	return "";
}
