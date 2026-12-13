#ifndef DEVICE_WEB_SERVER_H
#define DEVICE_WEB_SERVER_H

#include <esp_http_server.h>
#include <mutex>
#include <string>

class DeviceWebServer {
public:
    static DeviceWebServer& GetInstance();

    void Start();
    void Stop();
    bool IsRunning() const;

private:
    DeviceWebServer() = default;
    ~DeviceWebServer();

    DeviceWebServer(const DeviceWebServer&) = delete;
    DeviceWebServer& operator=(const DeviceWebServer&) = delete;

    static esp_err_t HandleIndex(httpd_req_t* req);
    static esp_err_t HandleGetStatus(httpd_req_t* req);
    static esp_err_t HandlePostSettings(httpd_req_t* req);
    static esp_err_t HandleEnterWifiConfig(httpd_req_t* req);
    static esp_err_t HandleOtaCheck(httpd_req_t* req);
    static esp_err_t HandleOtaUpdate(httpd_req_t* req);
    static esp_err_t HandleOtaStatus(httpd_req_t* req);

    mutable std::mutex mutex_;
    httpd_handle_t server_ = nullptr;
    bool mdns_started_ = false;

    // OTA state shared with WebUI
    mutable std::mutex ota_mutex_;
    std::string cached_latest_version_;
    std::string cached_firmware_url_;
    std::string ota_state_ = "idle";  // idle | updating | success | error
    int ota_progress_ = 0;
    size_t ota_speed_kbps_ = 0;
    std::string ota_message_;
};

#endif // DEVICE_WEB_SERVER_H
