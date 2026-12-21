#include "flow_filter.h"
#include "ekf.h"
#include "esp_log.h"
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "2D_FLOW_EKF";

// Bảo vệ X/P của EKF: predict chạy trong IMU task (250Hz/core1),
// update chạy trong flow task (20Hz/core0) — trước đây không có khoá.
static SemaphoreHandle_t s_flow_mutex = nullptr;

static inline bool flow_lock(void)
{
    return s_flow_mutex != nullptr &&
           xSemaphoreTake(s_flow_mutex, portMAX_DELAY) == pdTRUE;
}

static inline void flow_unlock(bool locked)
{
    if (locked)
        xSemaphoreGive(s_flow_mutex);
}

// Class EKF 1D ước lượng [Vị trí, Vận tốc]^T cho 1 trục (X hoặc Y)
class Axis2DEKF : public ekf
{
public:
    // 2 states (pos, vel), 1 input (accel)
    Axis2DEKF() : ekf(2, 1) {}

    void Init() override
    {
        X(0, 0) = 0.0f; // Position
        X(1, 0) = 0.0f; // Velocity

        // Hiệp phương sai P ban đầu
        P(0, 0) = 0.1f;
        P(0, 1) = 0.0f;
        P(1, 0) = 0.0f;
        P(1, 1) = 0.1f;

        // Nhiễu quá trình Q (gia tốc IMU)
        Q(0, 0) = 0.001f; // Nhiễu vị trí nhỏ
        Q(0, 1) = 0.0f;
        Q(1, 0) = 0.0f;
        Q(1, 1) = 0.5f; // TANG 0.3 -> 0.5: van toc bam flow nhanh hon (giam tre)
    }
    void ZeroVelocity()
    {
        X(1, 0) = 0.0f;  // Chỉ ép Vận tốc về 0 (X(0,0) Vị trí giữ nguyên)
        P(1, 1) = 0.01f; // Thu hẹp độ tin tưởng vận tốc về 0
        // Reset hiệp phương sai vị trí + giao (P00/P01) khi biết drone đang đứng yên
        // trên sàn. Trước đây chỉ set P11 -> P00/P01 phình lên khi predict lặp lại
        // (không có update) -> K0 > 1 -> lần update flow đầu tiên làm vị trí nhảy xa.
        P(0, 0) = 0.0f;
        P(0, 1) = P(1, 0) = 0.0f;
    }

    void LinearizeFG(dspm::Mat &x, float *u) override
    {
        // F matrix: pos_dot = vel, vel_dot = 0 (không có suy giảm vận tốc giả)
        F(0, 0) = 0.0f;
        F(0, 1) = 1.0f;
        F(1, 0) = 0.0f;
        F(1, 1) = 0.0f;

        // G matrix: input = accel
        G(0, 0) = 0.0f;
        G(1, 0) = 1.0f;
    }
};

static Axis2DEKF *s_ekf_x = nullptr;
static Axis2DEKF *s_ekf_y = nullptr;
static bool s_initialized = false;

extern "C"
{

    esp_err_t flow_filter_init(void)
    {
        if (s_ekf_x == nullptr)
            s_ekf_x = new Axis2DEKF();
        if (s_ekf_y == nullptr)
            s_ekf_y = new Axis2DEKF();

        if (s_flow_mutex == nullptr)
            s_flow_mutex = xSemaphoreCreateMutex();

        bool locked = flow_lock();
        s_ekf_x->Init();
        s_ekf_y->Init();
        s_initialized = true;
        flow_unlock(locked);
        ESP_LOGI(TAG, "2D Optical Flow Decoupled EKF (esp-dsp) Initialized successfully!");
        return ESP_OK;
    }

    void flow_filter_predict(float ax_world, float ay_world, float dt)
    {
        if (!s_initialized)
            return;

        float ux[1] = {ax_world};
        float uy[1] = {ay_world};

        bool locked = flow_lock();
        s_ekf_x->Process(ux, dt);
        s_ekf_y->Process(uy, dt);
        flow_unlock(locked);
    }

    void flow_filter_update(float vx_flow, float vy_flow, uint8_t qual)
    {
        if (!s_initialized)
            return;

        // Bỏ qua update nếu chất lượng bề mặt quan sát quá kém (SQUAL < 15)
        if (qual < 15)
            return;

        // Ma trận H = [0, 1] vì cảm biến Optical Flow đo VẬN TỐC (Velocity), không phải Vị trí
        dspm::Mat H(1, 2);
        H(0, 0) = 0.0f;
        H(0, 1) = 1.0f;

        // Nhiễu đo lường R động phụ thuộc vào chất lượng hình ảnh (SQUAL)
        // R động theo chất lượng hình ảnh (squal):
        //   squal >= 50: tin tưởng flow (R rất nhỏ)
        //   squal <  50: giảm dần độ tin (R tăng)
        float qf = (float)qual;
        float r_val;
        if (qf >= 50.0f)
        {
            r_val = 0.005f;
        }
        else
        {
            r_val = 0.005f + (50.0f - qf) * 0.004f;
            if (r_val > 0.30f)
                r_val = 0.30f;
        }
        float R[1] = {r_val};

        bool locked = flow_lock();

        // Update X Axis
        float meas_x[1] = {vx_flow};
        float exp_x[1] = {s_ekf_x->X(1, 0)}; // So sánh với s_ekf_x.vel
        s_ekf_x->Update(H, meas_x, exp_x, R);

        // Update Y Axis
        float meas_y[1] = {vy_flow};
        float exp_y[1] = {s_ekf_y->X(1, 0)}; // So sánh với s_ekf_y.vel
        s_ekf_y->Update(H, meas_y, exp_y, R);

        flow_unlock(locked);
    }

    void flow_filter_get_estimate(pos2d_estimate_t *est)
    {
        if (est != nullptr && s_initialized)
        {
            bool locked = flow_lock();
            est->x = s_ekf_x->X(0, 0);
            est->vx = s_ekf_x->X(1, 0);
            est->y = s_ekf_y->X(0, 0);
            est->vy = s_ekf_y->X(1, 0);
            flow_unlock(locked);
        }
    }
    void flow_filter_reset(void)
    {
        if (s_ekf_x != nullptr && s_ekf_y != nullptr)
        {
            bool locked = flow_lock();
            s_ekf_x->Init();
            s_ekf_y->Init();
            flow_unlock(locked);
        }
    }
    void flow_filter_zero_velocity(void)
    {
        if (s_ekf_x != nullptr && s_ekf_y != nullptr)
        {
            bool locked = flow_lock();
            s_ekf_x->ZeroVelocity();
            s_ekf_y->ZeroVelocity();
            flow_unlock(locked);
        }
    }
} // extern "C"