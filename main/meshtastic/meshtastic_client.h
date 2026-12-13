#ifndef MESHTASTIC_CLIENT_H
#define MESHTASTIC_CLIENT_H

#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <atomic>
#include <functional>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

struct MeshtasticMessage {
    uint32_t from = 0;
    uint32_t to = 0;
    std::string sender_name;
    std::string text;
    bool is_dm = false;
    uint8_t channel = 0;
    float rx_snr = 0.0f;
    uint32_t timestamp = 0;
};

struct MeshtasticNode {
    uint32_t num = 0;
    std::string user_id;
    std::string long_name;
    std::string short_name;
    float snr = 0.0f;
    uint32_t last_heard = 0;
};

class MeshtasticClient {
public:
    static MeshtasticClient& GetInstance();

    void Init(const std::string& host = "192.168.1.17", int port = 4403);
    void Start();
    void Stop();
    void SetHost(const std::string& host, int port = 4403);
    std::string GetHost() const;
    int GetPort() const;
    bool IsConnected() const;

    // Send text message (0xFFFFFFFF = broadcast / primary channel)
    bool SendTextMessage(const std::string& text, uint32_t to = 0xFFFFFFFF, uint8_t channel = 0);
    // Send direct message by node name or ID
    bool SendDirectMessage(const std::string& target_name_or_hex, const std::string& text);

    // Callbacks
    using MessageCallback = std::function<void(const MeshtasticMessage& msg)>;
    void SetOnMessageReceived(MessageCallback cb);

    // Message History
    std::vector<MeshtasticMessage> GetRecentMessages(size_t limit = 10);

    // Node DB lookup
    std::vector<MeshtasticNode> GetNodes();
    std::string GetNodeName(uint32_t node_num);
    uint32_t FindNodeByName(const std::string& name_or_hex);
    uint32_t GetMyNodeNum() const { return my_node_num_; }
    std::string GetMyNodeName() const;

    void HandleVoiceText(const std::string& text);

private:
    MeshtasticClient();
    ~MeshtasticClient();

    static void NetworkTask(void* param);
    void RunLoop();

    bool ConnectSocket();
    void CloseSocket();
    bool SendToRadioWantConfig();
    bool SendHeartbeat();
    bool SendRawToRadio(const void* pb_data, size_t pb_len);

    void HandleFromRadio(const uint8_t* payload, size_t len);

    std::string host_ = "192.168.1.17";
    int port_ = 4403;
    int sock_fd_ = -1;
    bool connected_ = false;
    bool config_completed_ = false;
    uint32_t want_config_nonce_ = 0;
    uint32_t last_heartbeat_time_ = 0;
    std::atomic<bool> enabled_{false};
    uint32_t my_node_num_ = 0;
    std::string my_long_name_ = "PiKa_3368";
    std::string my_short_name_ = "3368";

    mutable std::mutex mutex_;
    mutable std::mutex send_mutex_;
    std::vector<uint8_t> rx_buf_;
    std::map<uint32_t, MeshtasticNode> node_db_;
    std::vector<MeshtasticMessage> recent_messages_;
    MessageCallback on_message_received_;

    TaskHandle_t task_handle_ = nullptr;
};

#endif // MESHTASTIC_CLIENT_H
