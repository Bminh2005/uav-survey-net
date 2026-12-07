#!/usr/bin/env python3
"""Log 250Hz binary state từ port 8890 - dùng cho FFT"""
import socket, struct, time, csv, sys
from datetime import datetime
from pathlib import Path

DRONE_IP = "192.168.4.1"
CMD_PORT = 8888
STATE_PORT = 8890
LOG_DIR = Path.home()/"drone_logs"
LOG_DIR.mkdir(exist_ok=True)

STATE_FMT = '<15fHB?'
STATE_FIELDS = [
    "roll", "pitch", "yaw",
    "roll_deg", "pitch_deg", "yaw_deg",
    "gyro_x", "gyro_y", "gyro_z",
    "x", "y", "z",
    "vx", "vy", "vz",
    "dist_mm", "squal", "is_initialized"
]

assert struct.calcsize(STATE_FMT) == 64, "struct size mismatch!"

sock_rx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock_rx.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
sock_rx.bind(("0.0.0.0", STATE_PORT))
sock_rx.settimeout(0.5)

sock_tx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

def send_motor_test(thrust, active):
    flags = 0x02 if active else 0
    pkt = struct.pack('<4fBBxxf', 0,0,0,0, flags, 0, thrust)
    sock_tx.sendto(pkt, (DRONE_IP, CMD_PORT))

def log_motor_test(thrust=0.30, duration=5.0):
    print(f"\n=== LOG 250Hz: motor {thrust*100:.0f}% in {duration}s ===")
    print("⚠️ THÁO CÁNH, kẹp drone!")
    time.sleep(3)
    
    filename = LOG_DIR/f"bin_motor_{int(thrust*100)}pct_{datetime.now():%H%M%S}.csv"
    count = 0
    
    with open(filename, 'w', newline='') as f:
        writer = csv.writer(f)
        writer.writerow(["t"] + STATE_FIELDS)
        
        # Ramp up
        for i in range(50):
            send_motor_test(thrust * (i/50), True)
            time.sleep(0.02)
        
        # Log
        t0 = time.time()
        try:
            while time.time() - t0 < duration:
                send_motor_test(thrust, True)  # keep alive
                try:
                    data, _ = sock_rx.recvfrom(256)
                    if len(data) == 64:
                        vals = struct.unpack(STATE_FMT, data)
                        writer.writerow([time.time()-t0] + list(vals))
                        count += 1
                except socket.timeout:
                    pass
        except KeyboardInterrupt:
            pass
        
        # Ramp down + off
        for i in range(50):
            send_motor_test(thrust * (1 - i/50), True)
            time.sleep(0.02)
        send_motor_test(0, False)
        time.sleep(0.1)
        send_motor_test(0, False)
    
    print(f"[OK] {count} mẫu trong {duration}s → {count/duration:.0f}Hz thực")
    print(f"[OK] Log: {filename}")
    return filename

def fft_analyze(filename):
    import numpy as np
    from scipy import signal
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    
    import pandas as pd
    df = pd.read_csv(filename)
    
    # Ước lượng fs từ timestamp
    dt = np.diff(df['t'].values)
    fs = 1.0 / np.median(dt)
    print(f"\n=== FFT: fs={fs:.1f}Hz, {len(df)} samples ===")
    
    fig, axes = plt.subplots(3, 1, figsize=(12, 9))
    for i, axis in enumerate(['gyro_x', 'gyro_y', 'gyro_z']):
        v = df[axis].values * 57.2958  # rad/s → °/s
        f, Pxx = signal.welch(v, fs=fs, nperseg=min(2048, len(v)))
        
        axes[i].semilogy(f, Pxx)
        axes[i].set_ylabel(f"{axis} (°/s)²/Hz")
        axes[i].set_xlabel("Hz")
        axes[i].grid(True, which='both', alpha=0.3)
        
        # Tìm đỉnh
        peak_idx = np.argmax(Pxx[1:]) + 1  # bỏ DC
        peak_f = f[peak_idx]
        axes[i].axvline(peak_f, color='red', linestyle='--', alpha=0.5)
        axes[i].text(peak_f, Pxx[peak_idx], f' {peak_f:.1f}Hz',
                     color='red', fontsize=9)
    
    plt.tight_layout()
    out = filename.with_suffix('.png')
    plt.savefig(out, dpi=100)
    print(f"[OK] FFT: {out}")
    print(f"  [!] Giờ thấy được 0–{fs/2:.0f}Hz")

if __name__ == "__main__":
    thrust = float(sys.argv[1])/100 if len(sys.argv) > 1 else 0.30
    f = log_motor_test(thrust, duration=5.0)
    fft_analyze(f)