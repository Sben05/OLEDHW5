// HW5 fallback / diagnostic - NO display needed.
// USB serial is the screen, the LED is the demo.
//
//   - Scans the I2C bus, prints every address that answers
//   - Reports the IMU's WHO_AM_I value (tell me this number!)
//   - If the IMU talks: streams accel/gyro/temp over serial and blinks
//     the LED at a rate proportional to tilt (flat = slow, vertical = fast)
//   - If the IMU drops off the bus, logs it and rescans automatically
//
// Paste over HW5.c, build, flash. CMakeLists needs no changes.
// View output: VS Code bottom panel -> SERIAL MONITOR -> pick the Pico's
// COM port -> baud 115200 -> Start Monitoring.

#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/i2c.h"

#define HEARTBEAT_PIN 15
#define TIMEOUT_US    20000     // all I2C ops time out instead of hanging

// MPU6050 registers
#define PWR_MGMT_1   0x6B
#define ACCEL_CONFIG 0x1C
#define GYRO_CONFIG  0x1B
#define ACCEL_XOUT_H 0x3B
#define WHO_AM_I     0x75

static uint8_t mpu_addr = 0;    // 0 = not found yet

static bool mpu_write(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_write_timeout_us(i2c_default, mpu_addr, buf, 2, false, TIMEOUT_US) == 2;
}

static bool mpu_read_all(int16_t out[7]) {
    uint8_t reg = ACCEL_XOUT_H, buf[14];
    if (i2c_write_timeout_us(i2c_default, mpu_addr, &reg, 1, true, TIMEOUT_US) != 1) {
        return false;
    }
    if (i2c_read_timeout_us(i2c_default, mpu_addr, buf, 14, false, TIMEOUT_US) != 14) {
        return false;
    }
    for (int i = 0; i < 7; i++) {
        out[i] = (int16_t)(((uint16_t)buf[2 * i] << 8) | buf[2 * i + 1]);
    }
    return true;
}

// scan the bus; print results; return IMU address (0x68/0x69) or 0
static uint8_t scan_bus(void) {
    uint8_t hit = 0, rx;
    bool display_seen = false;
    printf("I2C scan: ");
    for (uint8_t a = 0x08; a <= 0x77; a++) {
        if (i2c_read_timeout_us(i2c_default, a, &rx, 1, false, 10000) >= 0) {
            printf("0x%02X ", a);
            if (a == 0x3C || a == 0x3D) { display_seen = true; }
            if (a == 0x68 || a == 0x69) { hit = a; }
        }
    }
    printf("| display %s | IMU %s\n",
           display_seen ? "ACKS (it is electrically fine!)" : "silent",
           hit ? "found" : "missing");
    return hit;
}

int main() {
    stdio_init_all();

    i2c_init(i2c_default, 100 * 1000);
    gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
    gpio_pull_up(PICO_DEFAULT_I2C_SDA_PIN);
    gpio_pull_up(PICO_DEFAULT_I2C_SCL_PIN);

    gpio_init(HEARTBEAT_PIN);
    gpio_set_dir(HEARTBEAT_PIN, GPIO_OUT);

    sleep_ms(3000);   // time to open the Serial Monitor after flashing

    int fails = 0, led = 0;
    uint32_t last_toggle = 0;

    while (true) {
        if (mpu_addr == 0) {
            // ---- search mode: triple-blink, scan, retry ----
            for (int i = 0; i < 3; i++) {
                gpio_put(HEARTBEAT_PIN, 1); sleep_ms(80);
                gpio_put(HEARTBEAT_PIN, 0); sleep_ms(80);
            }
            mpu_addr = scan_bus();
            if (mpu_addr != 0) {
                uint8_t reg = WHO_AM_I, who = 0;
                i2c_write_timeout_us(i2c_default, mpu_addr, &reg, 1, true, TIMEOUT_US);
                i2c_read_timeout_us(i2c_default, mpu_addr, &who, 1, false, TIMEOUT_US);
                printf("IMU at 0x%02X, WHO_AM_I = 0x%02X\n", mpu_addr, who);
                mpu_write(PWR_MGMT_1, 0x00);    // wake
                mpu_write(ACCEL_CONFIG, 0x00);  // +/- 2 g
                mpu_write(GYRO_CONFIG, 0x18);   // +/- 2000 dps
                fails = 0;
            } else {
                sleep_ms(1500);
            }
        } else {
            // ---- streaming mode ----
            int16_t d[7];
            if (mpu_read_all(d)) {
                fails = 0;
                float ax = d[0] * 0.000061f;
                float ay = d[1] * 0.000061f;
                float az = d[2] * 0.000061f;
                float temp = d[3] / 340.00f + 36.53f;
                printf("a: %6.2f %6.2f %6.2f g | t: %5.1f C\n", ax, ay, az, temp);

                // LED blink rate ~ tilt: flat = slow, vertical = flutter
                float tilt = (ax < 0 ? -ax : ax) + (ay < 0 ? -ay : ay);
                if (tilt > 1.0f) { tilt = 1.0f; }
                uint32_t period = 600 - (uint32_t)(520.0f * tilt);  // 600..80 ms
                uint32_t now = to_ms_since_boot(get_absolute_time());
                if (now - last_toggle > period) {
                    led = !led;
                    gpio_put(HEARTBEAT_PIN, led);
                    last_toggle = now;
                }
            } else {
                if (++fails > 5) {              // IMU vanished mid-run
                    printf("IMU lost - rescanning\n");
                    mpu_addr = 0;
                }
            }
            sleep_ms(10);   // ~100 Hz
        }
    }
}