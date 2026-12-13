#include "meshtastic_client.h"

#include <pb.h>
#include <pb_decode.h>
#include <pb_encode.h>
#include "meshtastic/mesh.pb.h"
#include "meshtastic/portnums.pb.h"

#include <esp_log.h>
#include <esp_random.h>
#include <esp_netif.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <cstring>
#include <algorithm>

#define TAG "MeshtasticClient"

static const uint8_t MAGIC_ONE = 0x94;
static const uint8_t MAGIC_TWO = 0xC3;

MeshtasticClient& MeshtasticClient::GetInstance() {
    static MeshtasticClient instance;
    return instance;
}

MeshtasticClient::MeshtasticClient() {
    my_node_num_ = 2997302120U; // 0xB2A73368 (PiKa_3368 default node number)
}

MeshtasticClient::~MeshtasticClient() {
    CloseSocket();
    if (task_handle_ != nullptr) {
        vTaskDelete(task_handle_);
        task_handle_ = nullptr;
    }
}

void MeshtasticClient::Init(const std::string& host, int port) {
    SetHost(host, port);
    if (task_handle_ == nullptr) {
        xTaskCreatePinnedToCore(NetworkTask, "mesh_net", 6144, this, 3, &task_handle_, 1);
        ESP_LOGI(TAG, "Meshtastic background client initialized for target %s:%d (waiting for Wi-Fi)", host_.c_str(), port_);
    }
}

void MeshtasticClient::Start() {
    enabled_ = true;
    ESP_LOGI(TAG, "Meshtastic client enabled/started");
}

void MeshtasticClient::Stop() {
    enabled_ = false;
    CloseSocket();
    ESP_LOGI(TAG, "Meshtastic client stopped");
}

void MeshtasticClient::SetHost(const std::string& host, int port) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (host_ != host || port_ != port) {
        host_ = host;
        port_ = port;
        ESP_LOGI(TAG, "Host updated to %s:%d, resetting connection", host_.c_str(), port_);
        CloseSocket();
    }
}

std::string MeshtasticClient::GetHost() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return host_;
}

int MeshtasticClient::GetPort() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return port_;
}

bool MeshtasticClient::IsConnected() const {
    return connected_;
}

void MeshtasticClient::SetOnMessageReceived(MessageCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    on_message_received_ = cb;
}

std::vector<MeshtasticMessage> MeshtasticClient::GetRecentMessages(size_t limit) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (recent_messages_.size() <= limit) {
        return recent_messages_;
    }
    return std::vector<MeshtasticMessage>(recent_messages_.end() - limit, recent_messages_.end());
}

std::vector<MeshtasticNode> MeshtasticClient::GetNodes() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MeshtasticNode> list;
    list.reserve(node_db_.size());
    for (const auto& pair : node_db_) {
        list.push_back(pair.second);
    }
    return list;
}

std::string MeshtasticClient::GetMyNodeName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!my_long_name_.empty()) {
        return my_long_name_;
    }
    return "PiKa_3368";
}

std::string MeshtasticClient::GetNodeName(uint32_t node_num) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (node_num == 0xFFFFFFFF) {
        return "Primary Channel";
    }
    auto it = node_db_.find(node_num);
    if (it != node_db_.end()) {
        if (!it->second.long_name.empty()) {
            return it->second.long_name;
        }
        if (!it->second.short_name.empty()) {
            return it->second.short_name;
        }
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "!%08x", (unsigned int)node_num);
    return std::string(buf);
}

uint32_t MeshtasticClient::FindNodeByName(const std::string& name_or_hex) {
    if (name_or_hex.empty() || name_or_hex == "broadcast" || name_or_hex == "all" || name_or_hex == "^all") {
        return 0xFFFFFFFF;
    }

    std::string lower_target = name_or_hex;
    std::transform(lower_target.begin(), lower_target.end(), lower_target.begin(), ::tolower);

    // If formatted as hex "!b2a73368" or "0xb2a73368"
    if (lower_target[0] == '!') {
        return strtoul(lower_target.c_str() + 1, nullptr, 16);
    }
    if (lower_target.rfind("0x", 0) == 0) {
        return strtoul(lower_target.c_str() + 2, nullptr, 16);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& pair : node_db_) {
        std::string l_long = pair.second.long_name;
        std::string l_short = pair.second.short_name;
        std::transform(l_long.begin(), l_long.end(), l_long.begin(), ::tolower);
        std::transform(l_short.begin(), l_short.end(), l_short.begin(), ::tolower);

        if (l_long == lower_target || l_short == lower_target ||
            l_long.find(lower_target) != std::string::npos) {
            return pair.first;
        }
    }

    // Try parsing as decimal node number
    char* endp = nullptr;
    unsigned long val = strtoul(name_or_hex.c_str(), &endp, 10);
    if (endp != name_or_hex.c_str() && *endp == '\0') {
        return static_cast<uint32_t>(val);
    }

    return 0; // Not found
}

bool MeshtasticClient::SendTextMessage(const std::string& text, uint32_t to, uint8_t channel) {
    if (!connected_ || sock_fd_ < 0) {
        ESP_LOGW(TAG, "Cannot send text: Meshtastic radio not connected");
        return false;
    }

    meshtastic_ToRadio to_radio = meshtastic_ToRadio_init_zero;
    to_radio.which_payload_variant = meshtastic_ToRadio_packet_tag;
    to_radio.packet.to = to;
    to_radio.packet.channel = channel;
    to_radio.packet.id = (uint32_t)esp_random();
    to_radio.packet.want_ack = (to != 0xFFFFFFFF);
    to_radio.packet.hop_limit = 3;
    to_radio.packet.hop_start = 3;
    to_radio.packet.priority = meshtastic_MeshPacket_Priority_RELIABLE;
    to_radio.packet.which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    to_radio.packet.decoded.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    to_radio.packet.decoded.want_response = false;

    size_t copy_len = std::min(text.length(), (size_t)sizeof(to_radio.packet.decoded.payload.bytes));
    memcpy(to_radio.packet.decoded.payload.bytes, text.data(), copy_len);
    to_radio.packet.decoded.payload.size = copy_len;

    uint8_t buffer[meshtastic_ToRadio_size + 4];
    pb_ostream_t stream = pb_ostream_from_buffer(buffer, sizeof(buffer));
    if (!pb_encode(&stream, meshtastic_ToRadio_fields, &to_radio)) {
        ESP_LOGE(TAG, "Nanopb ToRadio encode failed: %s", PB_GET_ERROR(&stream));
        return false;
    }

    bool ok = SendRawToRadio(buffer, stream.bytes_written);
    if (ok) {
        ESP_LOGI(TAG, "Dispatched Meshtastic text: '%s' to=0x%08X chan=%u id=0x%08X",
                 text.c_str(), (unsigned int)to, channel, (unsigned int)to_radio.packet.id);
        MeshtasticMessage sent_msg;
        sent_msg.from = my_node_num_;
        sent_msg.to = to;
        sent_msg.sender_name = GetMyNodeName();
        sent_msg.text = text;
        sent_msg.is_dm = (to != 0xFFFFFFFF);
        sent_msg.channel = channel;
        sent_msg.timestamp = esp_log_timestamp();

        std::lock_guard<std::mutex> lock(mutex_);
        recent_messages_.push_back(sent_msg);
        if (recent_messages_.size() > 20) {
            recent_messages_.erase(recent_messages_.begin());
        }
    }
    return ok;
}

bool MeshtasticClient::SendDirectMessage(const std::string& target_name_or_hex, const std::string& text) {
    uint32_t node_num = FindNodeByName(target_name_or_hex);
    if (node_num == 0) {
        ESP_LOGE(TAG, "Target node '%s' not found in NodeDB", target_name_or_hex.c_str());
        return false;
    }
    return SendTextMessage(text, node_num, 0);
}

void MeshtasticClient::CloseSocket() {
    connected_ = false;
    if (sock_fd_ >= 0) {
        close(sock_fd_);
        sock_fd_ = -1;
    }
}

bool MeshtasticClient::ConnectSocket() {
    CloseSocket();

    std::string host_copy;
    int port_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        host_copy = host_;
        port_copy = port_;
    }

    if (host_copy.empty()) {
        return false;
    }

    sock_fd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock_fd_ < 0) {
        ESP_LOGE(TAG, "Failed to create TCP socket: errno %d", errno);
        return false;
    }

    // Set non-blocking during connect to enforce 3-second timeout
    int flags = fcntl(sock_fd_, F_GETFL, 0);
    fcntl(sock_fd_, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in dest_addr;
    memset(&dest_addr, 0, sizeof(dest_addr));
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(port_copy);
    inet_pton(AF_INET, host_copy.c_str(), &dest_addr.sin_addr);

    int res = connect(sock_fd_, (struct sockaddr*)&dest_addr, sizeof(dest_addr));
    if (res < 0 && errno != EINPROGRESS) {
        ESP_LOGW(TAG, "Connect immediately failed to %s:%d: errno %d", host_copy.c_str(), port_copy, errno);
        CloseSocket();
        return false;
    }

    if (res < 0) {
        fd_set fdset;
        FD_ZERO(&fdset);
        FD_SET(sock_fd_, &fdset);
        struct timeval tv = {.tv_sec = 3, .tv_usec = 0};

        res = select(sock_fd_ + 1, nullptr, &fdset, nullptr, &tv);
        if (res <= 0) {
            ESP_LOGW(TAG, "Connect to %s:%d timed out (select returned %d)", host_copy.c_str(), port_copy, res);
            CloseSocket();
            return false;
        }

        int so_error = 0;
        socklen_t len = sizeof(so_error);
        getsockopt(sock_fd_, SOL_SOCKET, SO_ERROR, &so_error, &len);
        if (so_error != 0) {
            ESP_LOGW(TAG, "Socket error connecting to %s:%d: %d", host_copy.c_str(), port_copy, so_error);
            CloseSocket();
            return false;
        }
    }

    // Restore blocking mode
    fcntl(sock_fd_, F_SETFL, flags & ~O_NONBLOCK);

    // Set receive timeout
    struct timeval rcv_tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(sock_fd_, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));

    int nodelay = 1;
    setsockopt(sock_fd_, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    connected_ = true;
    ESP_LOGI(TAG, "Connected to Meshtastic node at %s:%d!", host_copy.c_str(), port_copy);

    // Request initial config and node info
    SendToRadioWantConfig();
    return true;
}

bool MeshtasticClient::SendRawToRadio(const void* pb_data, size_t pb_len) {
    std::lock_guard<std::mutex> lock(send_mutex_);
    if (sock_fd_ < 0 || !connected_) {
        return false;
    }

    uint8_t header[4];
    header[0] = MAGIC_ONE;
    header[1] = MAGIC_TWO;
    header[2] = (pb_len >> 8) & 0xFF;
    header[3] = pb_len & 0xFF;

    ssize_t sent = send(sock_fd_, header, 4, 0);
    if (sent != 4) {
        ESP_LOGE(TAG, "Failed to send header to radio: errno %d", errno);
        CloseSocket();
        return false;
    }

    sent = send(sock_fd_, pb_data, pb_len, 0);
    if (sent != (ssize_t)pb_len) {
        ESP_LOGE(TAG, "Failed to send protobuf payload to radio: errno %d", errno);
        CloseSocket();
        return false;
    }

    return true;
}

bool MeshtasticClient::SendToRadioWantConfig() {
    meshtastic_ToRadio to_radio = meshtastic_ToRadio_init_zero;
    to_radio.which_payload_variant = meshtastic_ToRadio_want_config_id_tag;
    want_config_nonce_ = (uint32_t)esp_random();
    to_radio.want_config_id = want_config_nonce_;

    uint8_t buffer[meshtastic_ToRadio_size + 4];
    pb_ostream_t stream = pb_ostream_from_buffer(buffer, sizeof(buffer));
    if (!pb_encode(&stream, meshtastic_ToRadio_fields, &to_radio)) {
        ESP_LOGE(TAG, "Failed to encode want_config ToRadio");
        return false;
    }

    ESP_LOGI(TAG, "Sending want_config to radio (nonce=%u)", (unsigned int)to_radio.want_config_id);
    return SendRawToRadio(buffer, stream.bytes_written);
}

bool MeshtasticClient::SendHeartbeat() {
    meshtastic_ToRadio to_radio = meshtastic_ToRadio_init_zero;
    to_radio.which_payload_variant = meshtastic_ToRadio_heartbeat_tag;
    to_radio.heartbeat.nonce = (uint32_t)esp_random();

    uint8_t buffer[meshtastic_ToRadio_size + 4];
    pb_ostream_t stream = pb_ostream_from_buffer(buffer, sizeof(buffer));
    if (!pb_encode(&stream, meshtastic_ToRadio_fields, &to_radio)) {
        ESP_LOGE(TAG, "Failed to encode heartbeat ToRadio");
        return false;
    }

    return SendRawToRadio(buffer, stream.bytes_written);
}

void MeshtasticClient::HandleFromRadio(const uint8_t* payload, size_t len) {
    meshtastic_FromRadio from_radio = meshtastic_FromRadio_init_zero;
    pb_istream_t stream = pb_istream_from_buffer(payload, len);

    if (!pb_decode(&stream, meshtastic_FromRadio_fields, &from_radio)) {
        ESP_LOGW(TAG, "Nanopb decode failed on FromRadio payload (%u bytes): %s",
                 (unsigned int)len, PB_GET_ERROR(&stream));
        return;
    }

    if (from_radio.which_payload_variant == meshtastic_FromRadio_my_info_tag) {
        std::lock_guard<std::mutex> lock(mutex_);
        my_node_num_ = from_radio.my_info.my_node_num;
        ESP_LOGI(TAG, "Radio MyNodeInfo received: node_num=0x%08X (%u)",
                 (unsigned int)my_node_num_, (unsigned int)my_node_num_);
    } else if (from_radio.which_payload_variant == meshtastic_FromRadio_node_info_tag) {
        const auto& ni = from_radio.node_info;
        std::lock_guard<std::mutex> lock(mutex_);
        MeshtasticNode node;
        node.num = ni.num;
        if (ni.has_user) {
            node.user_id = ni.user.id;
            node.long_name = ni.user.long_name;
            node.short_name = ni.user.short_name;
        }
        node.snr = ni.snr;
        node.last_heard = ni.last_heard;
        node_db_[ni.num] = node;

        if (ni.num == my_node_num_ && ni.has_user) {
            my_long_name_ = ni.user.long_name;
            my_short_name_ = ni.user.short_name;
            ESP_LOGI(TAG, "Host node long_name='%s', short_name='%s'",
                     my_long_name_.c_str(), my_short_name_.c_str());
        }
    } else if (from_radio.which_payload_variant == meshtastic_FromRadio_config_complete_id_tag) {
        config_completed_ = true;
        ESP_LOGI(TAG, "Meshtastic node config completed (id=%u) - radio ready for messaging!",
                 (unsigned int)from_radio.config_complete_id);
    } else if (from_radio.which_payload_variant == meshtastic_FromRadio_packet_tag) {
        const auto& pkt = from_radio.packet;

        ESP_LOGI(TAG, "FromRadio MeshPacket: from=0x%08X to=0x%08X chan=%u variant=%u id=0x%08X",
                 (unsigned int)pkt.from, (unsigned int)pkt.to, pkt.channel,
                 (unsigned int)pkt.which_payload_variant, (unsigned int)pkt.id);

        if (pkt.which_payload_variant == meshtastic_MeshPacket_decoded_tag) {
            ESP_LOGI(TAG, " -> decoded portnum=%d payload_size=%u",
                     pkt.decoded.portnum, (unsigned int)pkt.decoded.payload.size);

            if (pkt.decoded.portnum == meshtastic_PortNum_TEXT_MESSAGE_APP) {
                MeshtasticMessage msg;
                msg.from = pkt.from;
                msg.to = pkt.to;
                msg.channel = pkt.channel;
                msg.rx_snr = pkt.rx_snr;
                msg.timestamp = pkt.rx_time;
                msg.is_dm = (pkt.to != 0xFFFFFFFF);

                size_t payload_sz = pkt.decoded.payload.size;
                if (payload_sz > 0) {
                    msg.text = std::string(reinterpret_cast<const char*>(pkt.decoded.payload.bytes), payload_sz);
                }

                msg.sender_name = GetNodeName(pkt.from);

                ESP_LOGI(TAG, "Meshtastic TEXT received: [%s] from=%s text='%s' snr=%.1fdB",
                         msg.is_dm ? "DM" : "PRIMARY", msg.sender_name.c_str(), msg.text.c_str(), msg.rx_snr);

                MessageCallback cb = nullptr;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    recent_messages_.push_back(msg);
                    if (recent_messages_.size() > 20) {
                        recent_messages_.erase(recent_messages_.begin());
                    }
                    cb = on_message_received_;
                }

                if (cb != nullptr) {
                    cb(msg);
                }
            }
        } else if (pkt.which_payload_variant == meshtastic_MeshPacket_encrypted_tag) {
            ESP_LOGW(TAG, " -> MeshPacket is encrypted (%u bytes). Node could not decrypt with channel key.",
                     (unsigned int)pkt.encrypted.size);
        }
    }
}

void MeshtasticClient::RunLoop() {
    uint8_t chunk[512];

    while (true) {
        if (!enabled_) {
            esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            esp_netif_ip_info_t ip_info;
            if (netif != nullptr && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
                enabled_ = true;
                ESP_LOGI(TAG, "Wi-Fi IP acquired (0x%08x), enabling Meshtastic client", (unsigned int)ip_info.ip.addr);
            } else {
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
        }

        if (!connected_) {
            if (!ConnectSocket()) {
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            rx_buf_.clear();
            last_heartbeat_time_ = esp_log_timestamp();
        }

        // Send periodic heartbeat every 60 seconds
        uint32_t now = esp_log_timestamp();
        if (now - last_heartbeat_time_ > 60000) {
            SendHeartbeat();
            last_heartbeat_time_ = now;
        }

        // Read available stream data from socket
        ssize_t n = recv(sock_fd_, chunk, sizeof(chunk), 0);
        if (n > 0) {
            rx_buf_.insert(rx_buf_.end(), chunk, chunk + n);

            // Parse complete frames from accumulated buffer
            while (rx_buf_.size() >= 4) {
                if (rx_buf_[0] != MAGIC_ONE || rx_buf_[1] != MAGIC_TWO) {
                    // Discard 1 byte to find magic sync header
                    rx_buf_.erase(rx_buf_.begin());
                    continue;
                }

                size_t payload_len = (static_cast<size_t>(rx_buf_[2]) << 8) | rx_buf_[3];
                if (payload_len > 1024) {
                    // Invalid length, out of sync, discard magic byte
                    rx_buf_.erase(rx_buf_.begin());
                    continue;
                }

                if (rx_buf_.size() < 4 + payload_len) {
                    // Incomplete frame, wait for more data from socket
                    break;
                }

                // Process full frame
                HandleFromRadio(&rx_buf_[4], payload_len);

                // Consume frame from buffer
                rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + 4 + payload_len);
            }
        } else if (n == 0) {
            ESP_LOGW(TAG, "Meshtastic node closed connection");
            CloseSocket();
            vTaskDelay(pdMS_TO_TICKS(5000));
        } else {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                ESP_LOGE(TAG, "Socket recv error: errno %d", errno);
                CloseSocket();
                vTaskDelay(pdMS_TO_TICKS(5000));
            } else {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        }
    }
}

void MeshtasticClient::NetworkTask(void* param) {
    auto* client = static_cast<MeshtasticClient*>(param);
    client->RunLoop();
    vTaskDelete(nullptr);
}

void MeshtasticClient::HandleVoiceText(const std::string& raw_text) {
    std::string text = raw_text;
    std::transform(text.begin(), text.end(), text.begin(), ::tolower);

    // 1. Direct message voice triggers: "send meshtastic to [target] [message]"
    const char* dm_triggers[] = {
        "send meshtastic to ",
        "send meshtastic message to ",
        "send lora to ",
        "send radio to "
    };

    for (const char* dm_trig : dm_triggers) {
        size_t pos = text.find(dm_trig);
        if (pos != std::string::npos) {
            std::string remainder = raw_text.substr(pos + strlen(dm_trig));
            size_t space_pos = remainder.find(' ');
            if (space_pos != std::string::npos && space_pos + 1 < remainder.length()) {
                std::string target = remainder.substr(0, space_pos);
                std::string msg = remainder.substr(space_pos + 1);
                uint32_t to_node = FindNodeByName(target);
                if (to_node != 0) {
                    ESP_LOGI(TAG, "Voice text triggered Meshtastic DM to '%s' (0x%08X): '%s'",
                             target.c_str(), (unsigned int)to_node, msg.c_str());
                    SendTextMessage(msg, to_node, 0);
                    return;
                }
            }
        }
    }

    // 2. Broadcast voice triggers: "send meshtastic message [xyz]", "broadcast meshtastic [xyz]"
    const char* bc_triggers[] = {
        "send meshtastic message ",
        "send radio message ",
        "send lora message ",
        "send meshtastic ",
        "broadcast meshtastic ",
        "broadcast to mesh "
    };

    for (const char* trigger : bc_triggers) {
        size_t pos = text.find(trigger);
        if (pos != std::string::npos) {
            std::string msg_to_send = raw_text.substr(pos + strlen(trigger));
            if (!msg_to_send.empty()) {
                ESP_LOGI(TAG, "Voice text triggered Meshtastic broadcast: '%s'", msg_to_send.c_str());
                SendTextMessage(msg_to_send, 0xFFFFFFFF, 0);
                return;
            }
        }
    }
}
