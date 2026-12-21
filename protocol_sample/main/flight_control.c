#include "flight_control.h"
#include "esp_log.h"
#include <math.h>

#define RAD_TO_DEG (180.0f / 3.1415926535f)
#define DEG_TO_RAD (3.1415926535f / 180.0f)
// Mức ga lơ lửng nền chuẩn hóa (45%)

typedef struct
{
    float kp, ki, kd;
    float i_term;
    float last_input;
    float d_lpf; // [CẢI TIẾN XINWEI] Lưu giá trị D-term đã qua bộ lọc LPF
    float i_max;
    float out_max;
} pid_t;
static float s_current_motor_targets[4] = {0.0f, 0.0f, 0.0f, 0.0f};
// Các bộ điều khiển PID phân tầng
static pid_t pid_alt_pos, pid_alt_vel;
static pid_t pid_pos_x, pid_pos_y;
static pid_t pid_vel_x, pid_vel_y;
static pid_t pid_angle_roll, pid_angle_pitch;
static pid_t pid_rate_roll, pid_rate_pitch, pid_rate_yaw;

// Vị trí tham chiếu cho pos hold (chốt lúc cất cánh)
static float s_pos_ref_x = 0.0f, s_pos_ref_y = 0.0f;
static bool s_pos_ref_set = false;

static float s_motor_pwm[4] = {0.0f};
static float s_inverted_timer = 0.0f; // Bộ đếm thời gian lật ngửa
static const char *TAG = "FLIGHT_CTRL";
static flight_ctrl_debug_t s_debug_data = {0};

// --- THUẬT TOÁN PID COMPUTATION ĐÃ NÂNG CẤP BỘ LỌC D-TERM LPF ---
static inline float pid_compute(pid_t *pid, float setpoint, float input, float dt)
{
    if (dt < 0.0005f || dt > 0.02f)
    {                                    // reject bad dt
        return pid->i_term + pid->d_lpf; // keep previous output roughly
    }

    float error = setpoint - input;

    // P-term
    float p_out = pid->kp * error;

    // I-term với anti-windup (kẹp trực tiếp theo i_max)
    // BUG FIX: trước đây chia i_max/ki (≈200) khiến i_term gần như không bị giới hạn → windup.
    pid->i_term += pid->ki * error * dt;
    if (pid->i_term > pid->i_max)
        pid->i_term = pid->i_max;
    if (pid->i_term < -pid->i_max)
        pid->i_term = -pid->i_max;

    // D-term trên MEASUREMENT (không phải error) để tránh derivative kick
    float d_raw = -pid->kd * (input - pid->last_input) / dt;
    pid->last_input = input;

    // LPF alpha=0.15 @ 500Hz → fc ≈ 12Hz (chặn nhiễu motor mạnh hơn)
    pid->d_lpf += 0.15f * (d_raw - pid->d_lpf);

    // Clamp D-term cứng (0.05 của max torque)
    if (pid->d_lpf > 0.05f)
        pid->d_lpf = 0.05f;
    if (pid->d_lpf < -0.05f)
        pid->d_lpf = -0.05f;

    // Tổng hợp
    float output = p_out + pid->i_term + pid->d_lpf;
    if (output > pid->out_max)
        output = pid->out_max;
    if (output < -pid->out_max)
        output = -pid->out_max;

    return output;
}

static inline void pid_reset(pid_t *pid)
{
    pid->i_term = 0.0f;
    pid->last_input = 0.0f;
    pid->d_lpf = 0.0f;
}

void flight_control_init(void)
{
    // 1. CẤU HÌNH PHẦN CỨNG LEDC PWM DRIVER CHO 4 ĐỘNG CƠ
    ledc_timer_config_t ledc_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_PWM_RES,
        .freq_hz = LEDC_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    gpio_num_t motor_gpios[4] = {MOTOR_1_GPIO, MOTOR_2_GPIO, MOTOR_3_GPIO, MOTOR_4_GPIO};
    for (int i = 0; i < 4; i++)
    {
        ledc_channel_config_t ledc_channel = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = (ledc_channel_t)i,
            .timer_sel = LEDC_TIMER_0,
            .intr_type = LEDC_INTR_DISABLE,
            .gpio_num = motor_gpios[i],
            .duty = 0,
            .hpoint = 0};
        ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));
    }

    // 2. CẤU HÌNH BỘ THAM SỐ PID TỐI ƯU (CHUẨN XINWEI E1)

    // ============ TẦNG 4: RATE PID (VÒNG TRONG CÙNG) ============
    // CHẨN ĐOÁN (log 175534): ổn định, nhưng nghiêng +8° do mô-men lệch ~1% + leveling yếu.
    // Giữ kp/kd thấp (tránh lật); tăng I để bù nhanh mô-men lệch cố định.
    pid_rate_roll = (pid_t){.kp = 0.0008f, .ki = 0.001f, .kd = 0.0001f, .i_max = 0.08f, .out_max = 0.20f};
    pid_rate_pitch = (pid_t){.kp = 0.0008f, .ki = 0.001f, .kd = 0.0001f, .i_max = 0.08f, .out_max = 0.20f};
    pid_rate_yaw = (pid_t){.kp = 0.004f, .ki = 0.0002f, .kd = 0.000000f, .i_max = 0.08f, .out_max = 0.20f};
    // ============ TẦNG 3: ANGLE PID (GÓC NGHIÊNG → RATE MỤC TIÊU) ============
    pid_angle_roll = (pid_t){.kp = 1.5f, .ki = 0.0f, .kd = 0.0f, .i_max = 0.0f, .out_max = 80.0f};
    pid_angle_pitch = (pid_t){.kp = 1.5f, .ki = 0.0f, .kd = 0.0f, .i_max = 0.0f, .out_max = 80.0f};
    // ============ TẦNG 2: VELOCITY PID (POS HOLD OPTICAL FLOW) ============
    // Tăng kp 2.0→5.0: drift 0.42 m/s cần ~2.5° nghiêng để hãm kịp, kp=2.0 chỉ cho ~0.84°.
    pid_vel_x = (pid_t){.kp = 5.0f, .ki = 0.0f, .kd = 0.0f, .i_max = 0.0f, .out_max = 8.0f};
    pid_vel_y = (pid_t){.kp = 5.0f, .ki = 0.0f, .kd = 0.0f, .i_max = 0.0f, .out_max = 8.0f};
    // ============ TẦNG 1.5: POSITION PID (KÉO VỀ ĐIỂM XUẤT PHÁT) ============
    // Sai số vị trí (m) → vận tốc mục tiêu (m/s). I-term mạnh để bù trôi hệ thống (bias flow/accel).
    pid_pos_x = (pid_t){.kp = 1.0f, .ki = 0.15f, .kd = 0.0f, .i_max = 0.5f, .out_max = 0.5f};
    pid_pos_y = (pid_t){.kp = 1.0f, .ki = 0.15f, .kd = 0.0f, .i_max = 0.5f, .out_max = 0.5f};
    // ============ TẦNG ALT (chậm leo + đáp ứng vận tốc nhanh để hết vọt lốt) ============
    pid_alt_pos = (pid_t){.kp = 1.0f, .ki = 0.0f, .kd = 0.0f, .i_max = 0.0f, .out_max = 0.15f};
    pid_alt_vel = (pid_t){.kp = 0.40f, .ki = 0.03f, .kd = 0.00f, .i_max = 0.10f, .out_max = 0.15f};
    ESP_LOGI(TAG, "LEDC Motors & LPF Filtered PID Controller Initialized");
    flight_control_disarm_motors();
}

void flight_control_disarm_motors(void)
{
    for (int i = 0; i < 4; i++)
    {
        s_motor_pwm[i] = 0.0f;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i, 0);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i);
    }
}

// Helper hàm kẹp giá trị inline gọn gàng
static inline float clampf(float val, float min, float max)
{
    if (val < min)
        return min;
    if (val > max)
        return max;
    return val;
}
void flight_control_step(const uav_state_t *state, const drone_setpoint_t *setpoint, float dt)
{
    // === TELEMETRY LOGGING ===
    s_debug_data.z_target = setpoint->z_target;
    s_debug_data.z_state = state->z;
    s_debug_data.vx_state = state->vx;
    s_debug_data.vy_state = state->vy;
    s_debug_data.roll_deg = state->roll_deg;
    s_debug_data.pitch_deg = state->pitch_deg;
    s_debug_data.gyro_x = state->gyro_x * RAD_TO_DEG;
    s_debug_data.gyro_y = state->gyro_y * RAD_TO_DEG;
    s_debug_data.gyro_z = state->gyro_z * RAD_TO_DEG;

    static float s_ramped_z_target = 0.0f;
    static float s_filtered_target_pitch = 0.0f;
    static float s_filtered_target_roll = 0.0f;

    // === BẢO VỆ 1: KHI TẮT ĐỘNG CƠ (DISARM) ===
    if (!setpoint->armed)
    {
        s_inverted_timer = 0.0f;
        s_ramped_z_target = 0.0f;
        s_filtered_target_pitch = 0.0f;
        s_filtered_target_roll = 0.0f;

        s_debug_data.u_z = 0.0f;
        s_debug_data.target_pitch_deg = 0.0f;
        s_debug_data.target_roll_deg = 0.0f;
        s_debug_data.target_rate_roll = 0.0f;
        s_debug_data.target_rate_pitch = 0.0f;
        s_debug_data.u_roll = 0.0f;
        s_debug_data.u_pitch = 0.0f;
        s_debug_data.u_yaw = 0.0f;

        flight_control_disarm_motors();
        return;
    }
    if (setpoint->motor_test_active)
    {
        float t = clampf(setpoint->motor_test_thrust, 0.0f, 0.5f);
        for (int i = 0; i < 4; i++)
        {
            s_motor_pwm[i] = t;
            uint32_t duty = (uint32_t)(t * 2047.0f);
            ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i, duty);
            ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i);
        }
        // Cập nhật debug để telemetry phản ánh đúng
        s_debug_data.u_z = t;
        s_debug_data.u_roll = 0.0f;
        s_debug_data.u_pitch = 0.0f;
        s_debug_data.u_yaw = 0.0f;
        return; // bỏ qua toàn bộ logic bay
    }

    // === BẢO VỆ 2: INVERTED FAILSAFE (TÍNH THEO RADIAN ĐỒNG BỘ) ===
    float cos_tilt = cosf(state->roll_deg * DEG_TO_RAD) * cosf(state->pitch_deg * DEG_TO_RAD);
    if (cos_tilt < 0.0f) // Nghiêng vượt 90 độ
    {
        s_inverted_timer += dt;
        if (s_inverted_timer > 0.3f)
        {
            ESP_LOGE(TAG, "Inverted Failsafe Triggered! Tilt > 90deg. Disarming.");
            flight_control_disarm_motors();
            return;
        }
    }
    else
    {
        s_inverted_timer = 0.0f;
    }

    // === BẢO VỆ 3: RESET I-TERM KHI NẰM SÀN (TÁCH BIỆT CAO ĐỘ VÀ OPTICAL FLOW) ===
    if (setpoint->z_target <= 0.01f)
    {
        pid_reset(&pid_alt_pos);
        pid_reset(&pid_alt_vel);
    }

    // === BẢO VỆ 4 (KHÔI PHỤC): RESET PID ATTITUDE KHI CÒN TRÊN MẶT ĐẤT ===
    // Khi z < UNSTICK_ALTITUDE_M, xóa i-term & d-term của toàn bộ tầng attitude/rate/vel
    // để tránh windup + dao động trên mặt đất khi cất cánh (nguyên nhân chính gây "lắc lư" ở log 175531).
    // Chỉ giữ lại thành phần P để drone vẫn tự cân bằng nhẹ trong lúc chưa rời mặt đất.
    if (state->z < UNSTICK_ALTITUDE_M)
    {
        pid_reset(&pid_vel_x);
        pid_reset(&pid_vel_y);
        pid_reset(&pid_angle_roll);
        pid_reset(&pid_angle_pitch);
        pid_reset(&pid_rate_roll);
        pid_reset(&pid_rate_pitch);
        pid_reset(&pid_rate_yaw);
        s_filtered_target_pitch = 0.0f;
        s_filtered_target_roll = 0.0f;
    }

    // === TẦNG 1: ALTITUDE CONTROL (ĐÃ PHỤC HỒI RAMPING THỜI GIAN THỰC) ===
    if (setpoint->z_target > 0.01f)
    {
        if (s_ramped_z_target < setpoint->z_target)
        {
            s_ramped_z_target += 0.50f * dt; // Tăng 30cm/s khi cất cánh
            if (s_ramped_z_target > setpoint->z_target)
                s_ramped_z_target = setpoint->z_target;
        }
        else if (s_ramped_z_target > setpoint->z_target)
        {
            s_ramped_z_target -= 0.40f * dt; // Hạ 40cm/s khi hạ cánh
            if (s_ramped_z_target < setpoint->z_target)
                s_ramped_z_target = setpoint->z_target;
        }
    }
    else
    {
        s_ramped_z_target = 0.0f;
    }

    float target_thrust = 0.0f;

    if (s_ramped_z_target > 0.01f)
    {
        float z_error = s_ramped_z_target - state->z;
        float vz_target = clampf(pid_alt_pos.kp * z_error, -pid_alt_pos.out_max, pid_alt_pos.out_max);
        float thrust_offset = pid_compute(&pid_alt_vel, vz_target, state->vz, dt);
        thrust_offset = clampf(thrust_offset, -0.15f, 0.15f);

        target_thrust = HOVER_BASE_THRUST + thrust_offset;

        // Tilt compensation
        float cos_roll = cosf(state->roll_deg * DEG_TO_RAD);
        float cos_pitch = cosf(state->pitch_deg * DEG_TO_RAD);
        float tilt_comp = cos_roll * cos_pitch;
        if (tilt_comp < 0.85f)
            tilt_comp = 0.85f; // giới hạn bù tối đa 15%
        target_thrust /= tilt_comp;

        // ============ TAKEOFF BOOST: THAY ĐỔI HOÀN TOÀN ============
        // Boost NHỎ và giảm dần theo độ cao, không override clamp
        if (state->z < UNSTICK_ALTITUDE_M)
        {
            // Boost tỉ lệ nghịch với z: ở z=0 boost tối đa, ở z=8cm boost = 0
            float boost_ratio = 1.0f - (state->z / UNSTICK_ALTITUDE_M);
            float boost = 0.10f * boost_ratio; // giảm từ 0.15 → 0.10 để đỡ vọt lốt khi cất cánh
            target_thrust += boost;
        }

        // Clamp SAU CÙNG (bao gồm cả boost)
        target_thrust = clampf(target_thrust, 0.05f, 0.70f);
    }
    else
    {
        pid_reset(&pid_alt_vel);
        target_thrust = 0.06f;
    }

    // === TẦNG 2: POS HOLD (POSITION → VELOCITY → ANGLE) ===
    float target_pitch_deg = 0.0f;
    float target_roll_deg = 0.0f;

    if (state->z >= (UNSTICK_ALTITUDE_M - 0.03))
    {
        // Chốt vị trí tham chiếu khi mới rời mặt đất
        if (!s_pos_ref_set)
        {
            s_pos_ref_x = state->x;
            s_pos_ref_y = state->y;
            s_pos_ref_set = true;
        }
        // Vị trí → vận tốc mục tiêu (kéo drone về điểm xuất phát)
        float pos_vx = pid_compute(&pid_pos_x, s_pos_ref_x, state->x, dt);
        float pos_vy = pid_compute(&pid_pos_y, s_pos_ref_y, state->y, dt);
        // Vận tốc mục tiêu = pos hold + lệnh người dùng
        float vx_cmd = pos_vx + setpoint->vx_target;
        float vy_cmd = pos_vy + setpoint->vy_target;
        // Vận tốc → góc nghiêng
        target_pitch_deg = pid_compute(&pid_vel_x, vx_cmd, state->vx, dt);
        target_roll_deg = pid_compute(&pid_vel_y, vy_cmd, state->vy, dt);
    }
    else
    {
        pid_reset(&pid_vel_x);
        pid_reset(&pid_vel_y);
        pid_reset(&pid_pos_x);
        pid_reset(&pid_pos_y);
        s_pos_ref_set = false;
        s_filtered_target_pitch = 0.0f;
        s_filtered_target_roll = 0.0f;
    }
    s_filtered_target_pitch += 0.15f * (target_pitch_deg - s_filtered_target_pitch);
    s_filtered_target_roll += 0.15f * (target_roll_deg - s_filtered_target_roll);

    // === TẦNG 3: ATTITUDE ANGLE PID ===
    float target_rate_roll = pid_compute(&pid_angle_roll, s_filtered_target_roll, state->roll_deg, dt);
    float target_rate_pitch = pid_compute(&pid_angle_pitch, s_filtered_target_pitch, state->pitch_deg, dt);
    float target_rate_yaw = setpoint->yaw_rate_target;

    // === TẦNG 4: ATTITUDE RATE PID ===
    float roll_rate_deg = state->gyro_x * RAD_TO_DEG;
    float pitch_rate_deg = state->gyro_y * RAD_TO_DEG;
    float yaw_rate_deg = state->gyro_z * RAD_TO_DEG;

    float u_roll = pid_compute(&pid_rate_roll, target_rate_roll, roll_rate_deg, dt);
    float u_pitch = pid_compute(&pid_rate_pitch, target_rate_pitch, pitch_rate_deg, dt);
    // da chinh sua nguoc dau
    float u_yaw = pid_compute(&pid_rate_yaw, target_rate_yaw, yaw_rate_deg, dt);

    u_yaw = clampf(u_yaw, -0.30f, 0.30f);
    // Thêm ngay trước khi cộng vào target_thrust:
    u_roll = clampf(u_roll, -0.20f, 0.20f);
    u_pitch = clampf(u_pitch, -0.20f, 0.20f);
    // === TẦNG 5: MOTOR MIXER MATRIX ===
    // Yaw: +u_yaw → M2/M4 (CW) tăng. (Thực nghiệm log 192303: M2/M4 tăng → gz_filt tăng,
    // nên với gz_body=+gz_filt thì +u_yaw phải tăng M2/M4 để hồi tiếp âm.)
    float motor_targets[4];
    motor_targets[0] = target_thrust - u_pitch - u_roll - u_yaw; // M1 CCW (Front-Right)
    motor_targets[1] = target_thrust + u_pitch - u_roll + u_yaw; // M2 CW  (Rear-Right)
    motor_targets[2] = target_thrust + u_pitch + u_roll - u_yaw; // M3 CCW (Rear-Left)
    motor_targets[3] = target_thrust - u_pitch + u_roll + u_yaw; // M4 CW  (Front-Left)

    // === CHỐNG BÃO HÒA MIXER (MOTOR DESATURATION) ===
    float max_motor = motor_targets[0];
    for (int i = 1; i < 4; i++)
    {
        if (motor_targets[i] > max_motor)
            max_motor = motor_targets[i];
    }

    if (max_motor > MAX_MOTOR_PWM)
    {
        float excess = max_motor - MAX_MOTOR_PWM;
        for (int i = 0; i < 4; i++)
        {
            motor_targets[i] -= excess;
        }
    }

    // === CHỐT VÀ XUẤT XUNG PHẦN CỨNG LEDC PWM (ĐÃ PHỤC HỒI) ===
    for (int i = 0; i < 4; i++)
    {
        motor_targets[i] = clampf(motor_targets[i], MIN_MOTOR_PWM, MAX_MOTOR_PWM);

        // Limiter gia tốc PWM chống sụt áp LDO/Pin
        float max_step = MAX_PWM_SLEW_RATE * dt;
        float diff = motor_targets[i] - s_motor_pwm[i];
        diff = clampf(diff, -max_step, max_step);

        s_motor_pwm[i] += diff;
        s_current_motor_targets[i] = s_motor_pwm[i];

        uint32_t duty = (uint32_t)(s_motor_pwm[i] * 2047.0f);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)i);
    }

    // Lưu dữ liệu Telemetry
    s_debug_data.u_z = target_thrust;
    s_debug_data.target_pitch_deg = target_pitch_deg;
    s_debug_data.target_roll_deg = target_roll_deg;
    s_debug_data.target_rate_roll = target_rate_roll;
    s_debug_data.target_rate_pitch = target_rate_pitch;
    s_debug_data.u_roll = u_roll;
    s_debug_data.u_pitch = u_pitch;
    s_debug_data.u_yaw = u_yaw;
}

void flight_control_get_motors(float motors[4])
{
    if (motors == NULL)
        return;
    motors[0] = s_current_motor_targets[0];
    motors[1] = s_current_motor_targets[1];
    motors[2] = s_current_motor_targets[2];
    motors[3] = s_current_motor_targets[3];
}
void flight_control_get_debug(flight_ctrl_debug_t *out_debug)
{
    if (out_debug)
        *out_debug = s_debug_data;
}