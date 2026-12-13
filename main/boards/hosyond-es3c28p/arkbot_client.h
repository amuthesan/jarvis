#ifndef ARKBOT_CLIENT_H
#define ARKBOT_CLIENT_H

#include <string>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

class ArkbotClient {
public:
    static ArkbotClient& GetInstance();

    void Init();
    void SetHost(const std::string& host);
    std::string GetHost() const;

    bool Sit();
    bool Stand();
    bool CyberTwerk();
    bool HulaDance();
    bool MoonwalkGlide();
    bool BodyWave(int steps = 3);
    bool Turn180Right();
    bool StepBack(int steps = 3);
    bool StepForward(int steps = 3);
    bool StandHigh();
    bool StandLow();
    bool StandAtEase();
    bool SendAction(const std::string& action, int steps = 1, float speed = 1.0f);
    void HandleVoiceText(const std::string& text);

    void StartScanAsync();
    bool ScanLocalNetwork();
    bool IsScanning() const { return is_scanning_; }

private:
    ArkbotClient();
    ~ArkbotClient();

    struct ArkbotActionMsg {
        char action[32];
        int steps;
        float speed;
    };

    static void WorkerTask(void* param);
    static void ScannerTask(void* param);

    bool PostHttp(const std::string& action, int steps, float speed);
    bool ProbeIp(const std::string& ip, int timeout_ms = 250);
    std::string ScanSubnetForArkbot(uint32_t my_ip, uint32_t netmask);

    std::string host_;
    QueueHandle_t action_queue_ = nullptr;
    TaskHandle_t task_handle_ = nullptr;
    int64_t last_trigger_time_ms_ = 0;
    std::atomic<bool> is_scanning_{false};
    std::atomic<bool> robot_verified_{false};
};

#endif // ARKBOT_CLIENT_H
