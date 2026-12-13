#include "arkbot_client.h"
#include "board.h"
#include "display.h"
#include "settings.h"
#include <esp_network.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_netif.h>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <vector>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define TAG "ArkbotClient"

namespace {
void ParseHostPort(const std::string& input, std::string& out_host, int& out_port) {
    std::string s = input;
    if (s.rfind("http://", 0) == 0) {
        s = s.substr(7);
    } else if (s.rfind("https://", 0) == 0) {
        s = s.substr(8);
    }
    size_t slash_pos = s.find('/');
    if (slash_pos != std::string::npos) {
        s = s.substr(0, slash_pos);
    }
    size_t colon_pos = s.find(':');
    if (colon_pos != std::string::npos) {
        out_host = s.substr(0, colon_pos);
        out_port = atoi(s.substr(colon_pos + 1).c_str());
    } else {
        out_host = s;
        out_port = 80;
    }
}
} // namespace

ArkbotClient& ArkbotClient::GetInstance() {
    static ArkbotClient instance;
    return instance;
}

ArkbotClient::ArkbotClient() {
    Settings settings("arkbot", true);
    host_ = settings.GetString("host", "http://192.168.1.17");
    ESP_LOGI(TAG, "ArkbotClient initialized with saved host: %s", host_.c_str());
}

ArkbotClient::~ArkbotClient() {
    if (task_handle_ != nullptr) {
        vTaskDelete(task_handle_);
        task_handle_ = nullptr;
    }
    if (action_queue_ != nullptr) {
        vQueueDelete(action_queue_);
        action_queue_ = nullptr;
    }
}

void ArkbotClient::Init() {
    if (action_queue_ == nullptr) {
        action_queue_ = xQueueCreate(10, sizeof(ArkbotActionMsg));
    }
    if (task_handle_ == nullptr) {
        xTaskCreate(WorkerTask, "arkbot_worker", 4096, this, 3, &task_handle_);
        ESP_LOGI(TAG, "Arkbot async worker task started");
    }
}

void ArkbotClient::SetHost(const std::string& host) {
    host_ = host;
    Settings settings("arkbot", true);
    settings.SetString("host", host);
    ESP_LOGI(TAG, "Arkbot host updated to: %s", host_.c_str());
}

std::string ArkbotClient::GetHost() const {
    return host_;
}

void ArkbotClient::StartScanAsync() {
    if (is_scanning_.load()) {
        ESP_LOGI(TAG, "ARKBOT scan already in progress");
        return;
    }
    Init();
    xTaskCreate(ScannerTask, "arkbot_scanner", 4096, this, 2, nullptr);
}

void ArkbotClient::ScannerTask(void* param) {
    ArkbotClient* client = static_cast<ArkbotClient*>(param);
    client->ScanLocalNetwork();
    vTaskDelete(nullptr);
}

bool ArkbotClient::ProbeIp(const std::string& ip, int timeout_ms) {
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        return false;
    }

    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in dest_addr = {};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(80);
    inet_pton(AF_INET, ip.c_str(), &dest_addr.sin_addr);

    int res = connect(sock, (struct sockaddr*)&dest_addr, sizeof(dest_addr));
    if (res < 0 && errno == EINPROGRESS) {
        fd_set fdset;
        FD_ZERO(&fdset);
        FD_SET(sock, &fdset);
        struct timeval tv = { .tv_sec = 0, .tv_usec = timeout_ms * 1000 };
        if (select(sock + 1, nullptr, &fdset, nullptr, &tv) > 0) {
            int so_error = 0;
            socklen_t len = sizeof(so_error);
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_error, &len);
            if (so_error == 0) {
                res = 0;
            }
        }
    }

    if (res == 0) {
        // Connected! Switch back to blocking mode with short timeout to read HTTP response
        fcntl(sock, F_SETFL, flags);
        struct timeval tv_rw = { .tv_sec = 0, .tv_usec = 400000 }; // 400ms
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv_rw, sizeof(tv_rw));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv_rw, sizeof(tv_rw));

        char req[128];
        snprintf(req, sizeof(req), "GET /api/status HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", ip.c_str());
        send(sock, req, strlen(req), 0);

        char resp[300];
        int r = recv(sock, resp, sizeof(resp) - 1, 0);
        close(sock);

        if (r > 0) {
            resp[r] = '\0';
            if (strstr(resp, "ARK-BOT") != nullptr) {
                return true;
            }
        }
    } else {
        close(sock);
    }

    return false;
}

std::string ArkbotClient::ScanSubnetForArkbot(uint32_t my_ip, uint32_t netmask) {
    uint32_t base_net = my_ip & netmask;
    uint32_t host_count = (~netmask) - 1;
    if (host_count > 254) host_count = 254; // Limit to standard /24 scan depth

    struct SocketInfo {
        int fd;
        std::string ip;
    };

    const int BATCH_SIZE = 8;
    for (uint32_t i = 1; i <= host_count; i += BATCH_SIZE) {
        std::vector<SocketInfo> batch;

        for (uint32_t j = i; j < i + BATCH_SIZE && j <= host_count; j++) {
            uint32_t target_int = base_net | j;
            struct in_addr in;
            in.s_addr = htonl(target_int);
            char ip_buf[16];
            inet_ntop(AF_INET, &in, ip_buf, sizeof(ip_buf));

            int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s >= 0) {
                int flags = fcntl(s, F_GETFL, 0);
                fcntl(s, F_SETFL, flags | O_NONBLOCK);

                struct sockaddr_in dest = {};
                dest.sin_family = AF_INET;
                dest.sin_port = htons(80);
                dest.sin_addr = in;

                connect(s, (struct sockaddr*)&dest, sizeof(dest));
                batch.push_back({s, std::string(ip_buf)});
            }
        }

        if (batch.empty()) continue;

        fd_set write_fds;
        FD_ZERO(&write_fds);
        int max_fd = -1;
        for (const auto& item : batch) {
            FD_SET(item.fd, &write_fds);
            if (item.fd > max_fd) max_fd = item.fd;
        }

        struct timeval tv = { .tv_sec = 0, .tv_usec = 220000 }; // 220ms per batch
        int ready = select(max_fd + 1, nullptr, &write_fds, nullptr, &tv);

        std::string matched_ip;
        if (ready > 0) {
            for (const auto& item : batch) {
                if (FD_ISSET(item.fd, &write_fds)) {
                    int so_error = 0;
                    socklen_t len = sizeof(so_error);
                    getsockopt(item.fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
                    if (so_error == 0) {
                        // Connected! Check /api/status signature
                        int flags = fcntl(item.fd, F_GETFL, 0);
                        fcntl(item.fd, F_SETFL, flags & ~O_NONBLOCK);
                        struct timeval tv_rw = { .tv_sec = 0, .tv_usec = 350000 };
                        setsockopt(item.fd, SOL_SOCKET, SO_RCVTIMEO, &tv_rw, sizeof(tv_rw));
                        setsockopt(item.fd, SOL_SOCKET, SO_SNDTIMEO, &tv_rw, sizeof(tv_rw));

                        char req[128];
                        snprintf(req, sizeof(req), "GET /api/status HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", item.ip.c_str());
                        send(item.fd, req, strlen(req), 0);

                        char resp[256];
                        int r = recv(item.fd, resp, sizeof(resp) - 1, 0);
                        if (r > 0) {
                            resp[r] = '\0';
                            if (strstr(resp, "ARK-BOT") != nullptr) {
                                matched_ip = item.ip;
                                break;
                            }
                        }
                    }
                }
            }
        }

        // Close all open sockets in this batch
        for (const auto& item : batch) {
            close(item.fd);
        }

        if (!matched_ip.empty()) {
            return matched_ip;
        }

        // Yield briefly to keep system audio & Wi-Fi tasks responsive
        vTaskDelay(pdMS_TO_TICKS(15));
    }

    return "";
}

bool ArkbotClient::ScanLocalNetwork() {
    is_scanning_.store(true);
    ESP_LOGI(TAG, "Starting ARKBOT network scan...");

    auto display = Board::GetInstance().GetDisplay();
    if (display) {
        display->ShowNotification("SCANNING ARKBOT IP...", 2500);
    }

    // 1. Check current saved host first (fast-path ~60ms)
    std::string cur_host;
    int cur_port = 80;
    ParseHostPort(host_, cur_host, cur_port);
    if (!cur_host.empty() && cur_host != "arkbot.local") {
        ESP_LOGI(TAG, "Checking currently saved host (%s)...", cur_host.c_str());
        if (ProbeIp(cur_host, 350)) {
            ESP_LOGI(TAG, "ARKBOT active at current host: %s", host_.c_str());
            robot_verified_.store(true);
            if (display) {
                char msg[48];
                snprintf(msg, sizeof(msg), "ARKBOT LINKED: %s", cur_host.c_str());
                display->ShowNotification(msg, 3000);
            }
            is_scanning_.store(false);
            return true;
        }
    }

    // 2. Try mDNS hostname resolution (arkbot.local)
    ESP_LOGI(TAG, "Resolving mDNS arkbot.local...");
    struct hostent* he = gethostbyname("arkbot.local");
    if (he != nullptr && he->h_addr_list[0] != nullptr) {
        char ip_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, he->h_addr_list[0], ip_str, sizeof(ip_str));
        ESP_LOGI(TAG, "mDNS resolved arkbot.local -> %s", ip_str);
        if (ProbeIp(ip_str, 400)) {
            std::string new_host = "http://" + std::string(ip_str);
            SetHost(new_host);
            robot_verified_.store(true);
            ESP_LOGI(TAG, "ARKBOT found via mDNS at %s!", new_host.c_str());
            if (display) {
                char msg[48];
                snprintf(msg, sizeof(msg), "ARKBOT MATCHED: %s", ip_str);
                display->ShowNotification(msg, 3500);
            }
            is_scanning_.store(false);
            return true;
        }
    }

    // 3. Scan local subnet based on our active Wi-Fi interface IP & Netmask
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == nullptr) {
        netif = esp_netif_next(nullptr);
    }

    if (netif != nullptr) {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
            uint32_t my_ip = ntohl(ip_info.ip.addr);
            uint32_t netmask = ntohl(ip_info.netmask.addr);

            ESP_LOGI(TAG, "Starting parallel subnet sweep (My IP: " IPSTR ", Mask: " IPSTR ")...",
                     IP2STR(&ip_info.ip), IP2STR(&ip_info.netmask));

            std::string found_ip = ScanSubnetForArkbot(my_ip, netmask);
            if (!found_ip.empty()) {
                std::string new_host = "http://" + found_ip;
                SetHost(new_host);
                robot_verified_.store(true);
                ESP_LOGI(TAG, "ARKBOT MATCHED at %s!", new_host.c_str());
                if (display) {
                    char msg[48];
                    snprintf(msg, sizeof(msg), "ARKBOT MATCHED: %s", found_ip.c_str());
                    display->ShowNotification(msg, 4000);
                }
                is_scanning_.store(false);
                return true;
            }
        }
    }

    ESP_LOGW(TAG, "ARKBOT scan finished: Robot not found on local subnet.");
    if (display) {
        display->ShowNotification("ARKBOT NOT FOUND", 3000);
    }
    is_scanning_.store(false);
    return false;
}

void ArkbotClient::WorkerTask(void* param) {
    ArkbotClient* client = static_cast<ArkbotClient*>(param);
    ArkbotActionMsg msg;

    while (true) {
        if (xQueueReceive(client->action_queue_, &msg, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI(TAG, "Processing action from queue: %s (steps: %d, speed: %.1f)", msg.action, msg.steps, msg.speed);
            client->PostHttp(msg.action, msg.steps, msg.speed);
        }
    }
}

bool ArkbotClient::SendAction(const std::string& action, int steps, float speed) {
    Init();
    ArkbotActionMsg msg = {};
    strncpy(msg.action, action.c_str(), sizeof(msg.action) - 1);
    msg.steps = steps;
    msg.speed = speed;

    if (xQueueSend(action_queue_, &msg, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Action queue full, dropping action: %s", action.c_str());
        return false;
    }
    return true;
}

bool ArkbotClient::Sit() {
    ESP_LOGI(TAG, "Triggering action: SIT");
    return SendAction("sit", 1, 1.0f);
}

bool ArkbotClient::Stand() {
    ESP_LOGI(TAG, "Triggering action: STAND");
    return SendAction("stand", 1, 1.0f);
}

bool ArkbotClient::CyberTwerk() {
    ESP_LOGI(TAG, "Triggering action: CYBER TWERK (dance_twerk)");
    return SendAction("dance_twerk", 3, 1.0f);
}

bool ArkbotClient::HulaDance() {
    ESP_LOGI(TAG, "Triggering action: HULA DANCE (dance_hula)");
    return SendAction("dance_hula", 3, 1.0f);
}

bool ArkbotClient::MoonwalkGlide() {
    ESP_LOGI(TAG, "Triggering action: MOONWALK GLIDE (dance_moonwalk)");
    return SendAction("dance_moonwalk", 3, 1.0f);
}

bool ArkbotClient::BodyWave(int steps) {
    ESP_LOGI(TAG, "Triggering action: BODY WAVE (wave, %d steps)", steps);
    return SendAction("wave", steps, 1.0f);
}

bool ArkbotClient::Turn180Right() {
    ESP_LOGI(TAG, "Triggering action: TURN 180 RIGHT (turn_180_right)");
    return SendAction("turn_180_right", 8, 1.0f);
}

bool ArkbotClient::StepBack(int steps) {
    ESP_LOGI(TAG, "Triggering action: STEP BACK (%d steps)", steps);
    return SendAction("backward", steps, 1.0f);
}

bool ArkbotClient::StepForward(int steps) {
    ESP_LOGI(TAG, "Triggering action: STEP FORWARD (%d steps)", steps);
    return SendAction("forward", steps, 1.0f);
}

bool ArkbotClient::StandHigh() {
    ESP_LOGI(TAG, "Triggering action: STAND HIGH (stand_high)");
    return SendAction("stand_high", 1, 1.0f);
}

bool ArkbotClient::StandLow() {
    ESP_LOGI(TAG, "Triggering action: STAND LOW (set_height_low)");
    return SendAction("set_height_low", 1, 1.0f);
}

bool ArkbotClient::StandAtEase() {
    ESP_LOGI(TAG, "Triggering action: STAND AT EASE (stand)");
    return SendAction("stand", 1, 1.0f);
}

bool ArkbotClient::PostHttp(const std::string& action, int steps, float speed) {
    auto& board = Board::GetInstance();

    // Display feedback on LCD screen
    auto display = board.GetDisplay();
    if (display) {
        char ui_msg[64];
        snprintf(ui_msg, sizeof(ui_msg), "ARKBOT: %s", action.c_str());
        display->SetChatMessage("system", ui_msg);
    }

    std::string target_ip;
    int target_port = 80;
    ParseHostPort(host_, target_ip, target_port);

    char body[128];
    if (action == "sit" || action == "stand" || action == "stand_high" || action == "set_height_low") {
        snprintf(body, sizeof(body), "action=%s", action.c_str());
    } else {
        snprintf(body, sizeof(body), "action=%s&steps=%d&speed=%.1f", action.c_str(), steps, speed);
    }

    ESP_LOGI(TAG, "Sending HTTP POST to %s:%d/api/action [%s]", target_ip.c_str(), target_port, body);

    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock >= 0) {
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 }; // 2.0s timeout
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        struct sockaddr_in dest_addr = {};
        dest_addr.sin_family = AF_INET;
        dest_addr.sin_port = htons(target_port);

        bool addr_ok = false;
        if (inet_pton(AF_INET, target_ip.c_str(), &dest_addr.sin_addr) == 1) {
            addr_ok = true;
        } else {
            struct hostent* he = gethostbyname(target_ip.c_str());
            if (he != nullptr && he->h_addr_list[0] != nullptr) {
                dest_addr.sin_addr = *(struct in_addr*)he->h_addr_list[0];
                addr_ok = true;
            }
        }

        if (addr_ok && connect(sock, (struct sockaddr*)&dest_addr, sizeof(dest_addr)) == 0) {
            char req[256];
            int req_len = snprintf(req, sizeof(req),
                "POST /api/action HTTP/1.1\r\n"
                "Host: %s\r\n"
                "Content-Type: application/x-www-form-urlencoded\r\n"
                "Content-Length: %d\r\n"
                "Connection: close\r\n"
                "\r\n"
                "%s",
                target_ip.c_str(), (int)strlen(body), body);

            send(sock, req, req_len, 0);

            char resp[128];
            int r = recv(sock, resp, sizeof(resp) - 1, 0);
            close(sock);

            if (r > 0) {
                resp[r] = '\0';
                ESP_LOGI(TAG, "Direct HTTP response: %s", resp);
                robot_verified_.store(true);
                return (strstr(resp, "200 OK") != nullptr || strstr(resp, "accepted") != nullptr);
            }
        } else {
            ESP_LOGW(TAG, "Direct connect failed to %s:%d (errno: %d). Triggering auto-scan...",
                     target_ip.c_str(), target_port, errno);
            close(sock);
            robot_verified_.store(false);
            StartScanAsync();
        }
    }

    return false;
}

void ArkbotClient::HandleVoiceText(const std::string& text) {
    if (text.empty()) {
        return;
    }

    // Convert to lower case
    std::string lower;
    lower.resize(text.size());
    std::transform(text.begin(), text.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });

    ESP_LOGI(TAG, "Voice text intercept: '%s'", lower.c_str());

    // Debounce triggers within 1.5 seconds
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - last_trigger_time_ms_ < 1500) {
        return;
    }

    // Scan / Find ARKBOT
    if ((lower.find("scan") != std::string::npos && lower.find("arkbot") != std::string::npos) ||
        lower.find("find arkbot") != std::string::npos ||
        lower.find("locate arkbot") != std::string::npos ||
        lower.find("connect arkbot") != std::string::npos ||
        lower.find("search arkbot") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: SCAN FOR ARKBOT (raw: '%s')", text.c_str());
        StartScanAsync();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 1. Hula Hoop Dance
    if (lower.find("hula") != std::string::npos ||
        lower.find("hula hoop") != std::string::npos ||
        lower.find("hoop dance") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: HULA HOOP DANCE (raw: '%s')", text.c_str());
        HulaDance();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 2. Moonwalk Glide
    if (lower.find("moonwalk") != std::string::npos ||
        lower.find("moon walk") != std::string::npos ||
        lower.find("glide") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: MOONWALK GLIDE (raw: '%s')", text.c_str());
        MoonwalkGlide();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 3. Cyber Twerk
    if (lower.find("cyber twerk") != std::string::npos ||
        lower.find("twerk") != std::string::npos ||
        lower.find("booty") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: CYBER TWERK (raw: '%s')", text.c_str());
        CyberTwerk();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 4. Body Wave
    if (lower.find("body wave") != std::string::npos ||
        lower.find("hand wave") != std::string::npos ||
        lower.find("wave") != std::string::npos ||
        lower.find("waving") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: BODY WAVE (raw: '%s')", text.c_str());
        BodyWave(3);
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 5. Turn back (180 degree turn right)
    if (lower.find("turn back") != std::string::npos ||
        lower.find("turn around") != std::string::npos ||
        lower.find("turn 180") != std::string::npos ||
        lower.find("180 turn") != std::string::npos ||
        lower.find("u turn") != std::string::npos ||
        lower.find("u-turn") != std::string::npos ||
        lower.find("turn right 180") != std::string::npos ||
        lower.find("about face") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: TURN BACK 180 (raw: '%s')", text.c_str());
        Turn180Right();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 6. Stepback (move 3 steps back)
    if (lower.find("step back") != std::string::npos ||
        lower.find("stepback") != std::string::npos ||
        lower.find("steps back") != std::string::npos ||
        lower.find("move back") != std::string::npos ||
        lower.find("walk back") != std::string::npos ||
        lower.find("go back") != std::string::npos ||
        lower.find("backward") != std::string::npos ||
        lower.find("back up") != std::string::npos ||
        lower.find("retreat") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STEP BACK 3 STEPS (raw: '%s')", text.c_str());
        StepBack(3);
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 7. Step Forward (move 3 step forward)
    if (lower.find("step forward") != std::string::npos ||
        lower.find("stepforward") != std::string::npos ||
        lower.find("steps forward") != std::string::npos ||
        lower.find("move forward") != std::string::npos ||
        lower.find("walk forward") != std::string::npos ||
        lower.find("go forward") != std::string::npos ||
        lower.find("forward") != std::string::npos ||
        lower.find("step front") != std::string::npos ||
        lower.find("advance") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STEP FORWARD 3 STEPS (raw: '%s')", text.c_str());
        StepForward(3);
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 8. Stand High
    if (lower.find("stand high") != std::string::npos ||
        lower.find("stand tall") != std::string::npos ||
        lower.find("high stand") != std::string::npos ||
        lower.find("stand up high") != std::string::npos ||
        lower.find("tall stance") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STAND HIGH (raw: '%s')", text.c_str());
        StandHigh();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 9. Stand low
    if (lower.find("stand low") != std::string::npos ||
        lower.find("low stand") != std::string::npos ||
        lower.find("crouch") != std::string::npos ||
        lower.find("duck down") != std::string::npos ||
        lower.find("low stance") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STAND LOW (raw: '%s')", text.c_str());
        StandLow();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 10. Stand at ease
    if (lower.find("stand at ease") != std::string::npos ||
        lower.find("at ease") != std::string::npos ||
        lower.find("neutral stand") != std::string::npos ||
        lower.find("normal stand") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STAND AT EASE (raw: '%s')", text.c_str());
        StandAtEase();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 11. Sit
    if (lower.find("sit down") != std::string::npos ||
        lower.find("sit") != std::string::npos ||
        lower.find("lay down") != std::string::npos ||
        lower.find("rest") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: SIT (raw: '%s')", text.c_str());
        Sit();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 12. Stand
    if (lower.find("stand up") != std::string::npos ||
        lower.find("stand") != std::string::npos ||
        lower.find("get up") != std::string::npos ||
        lower.find("rise") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: STAND (raw: '%s')", text.c_str());
        Stand();
        last_trigger_time_ms_ = now_ms;
        return;
    }

    // 13. General Dance
    if (lower.find("dance") != std::string::npos) {
        ESP_LOGI(TAG, "Voice match: GENERAL DANCE -> Hula (raw: '%s')", text.c_str());
        HulaDance();
        last_trigger_time_ms_ = now_ms;
        return;
    }
}
