#include "device_web_server.h"

#include "application.h"
#include "audio_codec.h"
#include "board.h"
#include "display.h"
#include "ota.h"
#include "wifi_board.h"

#include <cJSON.h>
#include <esp_app_desc.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mdns.h>
#include <wifi_manager.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#define TAG "DeviceWebServer"

extern const char device_control_html_start[] asm("_binary_device_control_html_start");

DeviceWebServer& DeviceWebServer::GetInstance() {
    static DeviceWebServer instance;
    return instance;
}

DeviceWebServer::~DeviceWebServer() {
    Stop();
}

bool DeviceWebServer::IsRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return server_ != nullptr;
}

void DeviceWebServer::Start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (server_ != nullptr) {
        return;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;
    config.max_uri_handlers = 12;
    config.recv_wait_timeout = 15;
    config.send_wait_timeout = 15;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&server_, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start local DeviceWebServer: %s", esp_err_to_name(err));
        server_ = nullptr;
        return;
    }

    const httpd_uri_t routes[] = {
        { .uri = "/",                .method = HTTP_GET,  .handler = HandleIndex,           .user_ctx = this },
        { .uri = "/api/status",      .method = HTTP_GET,  .handler = HandleGetStatus,       .user_ctx = this },
        { .uri = "/api/settings",    .method = HTTP_POST, .handler = HandlePostSettings,    .user_ctx = this },
        { .uri = "/api/wifi_config", .method = HTTP_POST, .handler = HandleEnterWifiConfig, .user_ctx = this },
        { .uri = "/api/ota/check",   .method = HTTP_GET,  .handler = HandleOtaCheck,        .user_ctx = this },
        { .uri = "/api/ota/update",  .method = HTTP_POST, .handler = HandleOtaUpdate,       .user_ctx = this },
        { .uri = "/api/ota/status",  .method = HTTP_GET,  .handler = HandleOtaStatus,       .user_ctx = this },
    };

    for (const auto& route : routes) {
        httpd_register_uri_handler(server_, &route);
    }

    // Start mDNS responder for http://sg.local
    if (!mdns_started_) {
        esp_err_t mdns_err = mdns_init();
        if (mdns_err == ESP_OK) {
            mdns_hostname_set("sg");
            mdns_instance_name_set("A LAB SG Edition");
            mdns_txt_item_t txt[] = {
                { "board", "hosyond-es3c28p" },
                { "edition", "SG" },
            };
            mdns_service_add("A LAB SG Edition", "_http", "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
            mdns_started_ = true;
            ESP_LOGI(TAG, "mDNS responder started: http://sg.local");
        } else {
            ESP_LOGW(TAG, "Failed to initialize mDNS: %s", esp_err_to_name(mdns_err));
        }
    }

    auto ip = WifiManager::GetInstance().GetIpAddress();
    ESP_LOGI(TAG, "A LAB SG Edition WebUI started at http://sg.local (http://%s)", ip.c_str());
}

void DeviceWebServer::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mdns_started_) {
        mdns_free();
        mdns_started_ = false;
    }
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
        ESP_LOGI(TAG, "Local DeviceWebServer stopped");
    }
}

esp_err_t DeviceWebServer::HandleIndex(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, device_control_html_start, strlen(device_control_html_start));
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandleGetStatus(httpd_req_t* req) {
    auto& board = Board::GetInstance();
    auto& wifi = WifiManager::GetInstance();
    auto app_desc = esp_app_get_description();

    cJSON* root = cJSON_CreateObject();
    if (!root) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    int volume = 70;
    if (auto* codec = board.GetAudioCodec()) {
        volume = codec->output_volume();
    }
    std::string visual = "halo";
    if (auto* display = board.GetDisplay()) {
        visual = display->GetVisualStyle();
    }

    cJSON_AddStringToObject(root, "version", app_desc ? app_desc->version : "unknown");
    cJSON_AddNumberToObject(root, "volume", volume);
    cJSON_AddStringToObject(root, "visual", visual.c_str());
    cJSON_AddStringToObject(root, "ssid", wifi.GetSsid().c_str());
    cJSON_AddStringToObject(root, "ip", wifi.GetIpAddress().c_str());
    cJSON_AddNumberToObject(root, "rssi", wifi.GetRssi());

    int battery_level = 0;
    bool charging = false, discharging = false;
    if (board.GetBatteryLevel(battery_level, charging, discharging)) {
        cJSON_AddNumberToObject(root, "battery", battery_level);
        cJSON_AddBoolToObject(root, "charging", charging);
    }

    float temp = 0.0f, hum = 0.0f;
    if (board.GetEnvironment(temp, hum)) {
        cJSON_AddNumberToObject(root, "temperature", roundf(temp * 10.0f) / 10.0f);
        if (hum > 0.0f) {
            cJSON_AddNumberToObject(root, "humidity", roundf(hum * 10.0f) / 10.0f);
        }
    }

    char* json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "JSON print failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, json_str, strlen(json_str));
    free(json_str);
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandlePostSettings(httpd_req_t* req) {
    size_t len = req->content_len;
    if (len == 0 || len > 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid payload size");
        return ESP_FAIL;
    }

    std::string body(len, '\0');
    int received = httpd_req_recv(req, body.data(), len);
    if (received <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to read body");
        return ESP_FAIL;
    }
    body.resize(received);

    cJSON* json = cJSON_Parse(body.c_str());
    if (!json) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    bool has_volume = false;
    int new_volume = 70;
    cJSON* vol_item = cJSON_GetObjectItemCaseSensitive(json, "volume");
    if (cJSON_IsNumber(vol_item)) {
        new_volume = vol_item->valueint;
        if (new_volume < 0) new_volume = 0;
        if (new_volume > 100) new_volume = 100;
        has_volume = true;
    }

    bool has_visual = false;
    std::string new_visual;
    cJSON* vis_item = cJSON_GetObjectItemCaseSensitive(json, "visual");
    if (cJSON_IsString(vis_item) && vis_item->valuestring != nullptr) {
        new_visual = vis_item->valuestring;
        has_visual = true;
    }

    cJSON_Delete(json);

    if (has_volume || has_visual) {
        Application::GetInstance().Schedule([has_volume, new_volume, has_visual, new_visual]() {
            auto& board = Board::GetInstance();
            if (has_volume) {
                if (auto* codec = board.GetAudioCodec()) {
                    codec->SetOutputVolume(new_volume);
                }
                if (auto* display = board.GetDisplay()) {
                    char msg[32];
                    snprintf(msg, sizeof(msg), "Volume: %d%%", new_volume);
                    display->ShowNotification(msg, 1800);
                }
            }
            if (has_visual) {
                if (auto* display = board.GetDisplay()) {
                    display->SetVisualStyle(new_visual);
                }
            }
        });
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandleEnterWifiConfig(httpd_req_t* req) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);

    Application::GetInstance().Schedule([]() {
        auto* wifi_board = static_cast<WifiBoard*>(&Board::GetInstance());
        wifi_board->EnterWifiConfigMode();
    });
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandleOtaCheck(httpd_req_t* req) {
    auto* self = static_cast<DeviceWebServer*>(req->user_ctx);

    Ota ota;
    bool ok = ota.CheckGithubRelease();

    if (ok) {
        std::lock_guard<std::mutex> lock(self->ota_mutex_);
        self->cached_latest_version_ = ota.GetFirmwareVersion();
        self->cached_firmware_url_ = ota.GetFirmwareUrl();
    }

    cJSON* root = cJSON_CreateObject();
    if (!root) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    cJSON_AddBoolToObject(root, "ok", ok);
    cJSON_AddStringToObject(root, "current_version", ota.GetCurrentVersion().c_str());
    cJSON_AddStringToObject(root, "latest_version", ota.GetFirmwareVersion().c_str());
    cJSON_AddBoolToObject(root, "has_update", ota.HasNewVersion());
    cJSON_AddStringToObject(root, "firmware_url", ota.GetFirmwareUrl().c_str());
    cJSON_AddStringToObject(root, "error", ota.GetLastCheckError().c_str());

    char* json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "JSON print failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, json_str, strlen(json_str));
    free(json_str);
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandleOtaUpdate(httpd_req_t* req) {
    auto* self = static_cast<DeviceWebServer*>(req->user_ctx);

    std::string target_url;
    std::string target_version;

    if (req->content_len > 0 && req->content_len <= 1024) {
        std::string body(req->content_len, '\0');
        int received = httpd_req_recv(req, body.data(), req->content_len);
        if (received > 0) {
            body.resize(received);
            cJSON* json = cJSON_Parse(body.c_str());
            if (json) {
                cJSON* url_item = cJSON_GetObjectItemCaseSensitive(json, "url");
                cJSON* ver_item = cJSON_GetObjectItemCaseSensitive(json, "version");
                if (cJSON_IsString(url_item) && url_item->valuestring) {
                    target_url = url_item->valuestring;
                }
                if (cJSON_IsString(ver_item) && ver_item->valuestring) {
                    target_version = ver_item->valuestring;
                }
                cJSON_Delete(json);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(self->ota_mutex_);
        if (self->ota_state_ == "updating") {
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, "{\"success\":false,\"error\":\"Update already in progress\"}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }
        if (target_url.empty()) {
            target_url = self->cached_firmware_url_;
            target_version = self->cached_latest_version_;
        }
        if (target_url.empty()) {
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Connection", "close");
            httpd_resp_send(req, "{\"success\":false,\"error\":\"No firmware URL available. Check for updates first.\"}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }
        self->ota_state_ = "updating";
        self->ota_progress_ = 0;
        self->ota_speed_kbps_ = 0;
        self->ota_message_ = "Starting firmware download...";
    }

    struct OtaTaskCtx {
        DeviceWebServer* server;
        std::string url;
        std::string version;
    };
    auto* ctx = new OtaTaskCtx{ self, target_url, target_version };

    BaseType_t created = xTaskCreate([](void* arg) {
        std::unique_ptr<OtaTaskCtx> ctx(static_cast<OtaTaskCtx*>(arg));
        auto* self = ctx->server;

        bool ok = Application::GetInstance().UpgradeFirmware(
            ctx->url,
            ctx->version,
            [self](int progress, size_t speed) {
                std::lock_guard<std::mutex> lock(self->ota_mutex_);
                self->ota_progress_ = progress;
                self->ota_speed_kbps_ = speed / 1024;
                if (progress >= 100) {
                    self->ota_state_ = "success";
                    self->ota_message_ = "Firmware verified! Rebooting device...";
                } else {
                    self->ota_message_ = "Downloading & flashing firmware...";
                }
            });

        if (!ok) {
            std::lock_guard<std::mutex> lock(self->ota_mutex_);
            self->ota_state_ = "error";
            self->ota_message_ = "Firmware update failed. Check Wi-Fi and try again.";
        }
        vTaskDelete(nullptr);
    }, "web_ota_task", 8192, ctx, 4, nullptr);

    if (created != pdPASS) {
        delete ctx;
        std::lock_guard<std::mutex> lock(self->ota_mutex_);
        self->ota_state_ = "error";
        self->ota_message_ = "Failed to start OTA task";
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Connection", "close");
        httpd_resp_send(req, "{\"success\":false,\"error\":\"Failed to start update task\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, "{\"success\":true}", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t DeviceWebServer::HandleOtaStatus(httpd_req_t* req) {
    auto* self = static_cast<DeviceWebServer*>(req->user_ctx);

    cJSON* root = cJSON_CreateObject();
    if (!root) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    {
        std::lock_guard<std::mutex> lock(self->ota_mutex_);
        cJSON_AddStringToObject(root, "state", self->ota_state_.c_str());
        cJSON_AddNumberToObject(root, "progress", self->ota_progress_);
        cJSON_AddNumberToObject(root, "speed_kbps", static_cast<double>(self->ota_speed_kbps_));
        cJSON_AddStringToObject(root, "message", self->ota_message_.c_str());
    }

    char* json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "JSON print failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, json_str, strlen(json_str));
    free(json_str);
    return ESP_OK;
}
