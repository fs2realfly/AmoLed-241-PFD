#pragma once

/*
 * Pin map: Waveshare ESP32-S3-Touch-AMOLED-2.41, hardware V2 (Rev2.0).
 *
 * Sources (board documentation, cross-checked 2026-11-23):
 *  - Waveshare docs "V1 vs. V2 Differences" table (docs.waveshare.com)
 *  - CircuitPython board definition for this board (V1 baseline: bus pins,
 *    I2C addresses; the V1->V2 differences are exactly the pins listed in
 *    Waveshare's table, everything else is unchanged)
 *  - Community ESPHome device config for this board (TCA9554 map, addresses)
 *
 * V2-specific wiring (differs from V1):
 *   OLED_RESET = TCA9554 EXIO0      (V1: GPIO21)
 *   TP_RESET   = TCA9554 EXIO1      (V1: GPIO3)
 *   OLED_TE    = GPIO21             (V1: EXIO0) - not used by this firmware
 *   TP_INT     = GPIO3              (V1: EXIO2) - touch is polled, not used
 *   RTC_INT    = TCA9554 EXIO2      (V1: EXIO4 shared) - not used
 *   EXIO_INT   = GPIO18             (V2 only)   - not used
 */

/* Shared I2C bus: FT6336 touch, QMI8658 IMU, PCF85063 RTC, TCA9554 expander */
#define PIN_I2C_SDA          47
#define PIN_I2C_SCL          48
#define I2C_PORT_NUM         0
#define I2C_FREQ_HZ          400000

#define ADDR_TCA9554         0x20
#define ADDR_FT6336          0x38
#define ADDR_PCF85063        0x51
#define ADDR_QMI8658         0x6B   /* SA0 high (QMI8658C) */

/* TCA9554 expander pins, V2 assignment */
#define EXIO_OLED_RESET      0      /* output: display reset, active low */
#define EXIO_TP_RESET        1      /* output: touch reset, active low */
#define EXIO_RTC_INT         2      /* input, unused */
#define EXIO_IMU_INT2        3      /* input, unused */
#define EXIO_IMU_INT1        4      /* input, unused */

/* QSPI display (RM690B0), same on V1/V2 */
#define PIN_LCD_CS           9
#define PIN_LCD_CLK          10
#define PIN_LCD_D0           11
#define PIN_LCD_D1           12
#define PIN_LCD_D2           13
#define PIN_LCD_D3           14
#define LCD_H_RES_NATIVE     450    /* portrait */
#define LCD_V_RES_NATIVE     600
#define LCD_X_OFFSET         16     /* native panel column offset; applied as
                                     * the RASET (y) gap because MADCTL MV
                                     * exchanges row/column addressing */
#define LCD_H_RES            600    /* landscape after MADCTL MX|MV */
#define LCD_V_RES            450

/* GPIO16: battery-path hold/latch (BAT_ON in the vendor examples; the
 * rsvpnano bring-up notes call it "battery hold"). Driven high so the
 * board stays on when running from the lithium battery. It is not a
 * panel power gate: on V2 there is no EXIO panel-power enable at all
 * (V1's PWR_EN on EXIO1 is "mapping no longer used" on V2). */
#define PIN_LCD_POWER        16

/* BOOT button (GPIO0): runtime attitude-zero ("cage") input.
 * Short press = set attitude zero, long press (>= 2 s) = clear.
 * Holding it during power-on/reset still enters ROM download mode;
 * that is hardware behaviour and unchanged. Nothing else in this
 * project uses GPIO0. */
#define PIN_BOOT_BTN         0

/* Exposed UART header (the board's broken-out UART, GPIO43/44).
 * NOT shared with USB: the Type-C port uses native USB on GPIO19/20,
 * which carries flashing + the serial console. UART0's ROM function also
 * sits on 43/44 but the IDF console is on USB Serial/JTAG, and we drive
 * the GPS with UART peripheral 1, so nothing else claims these pins.
 *   Board TX (GPIO43) -> LC76G RX
 *   Board RX (GPIO44) <- LC76G TX                                        */
#define PIN_GPS_TX           43
#define PIN_GPS_RX           44
#define GPS_UART_NUM         1
#define GPS_UART_BAUD        9600   /* LC76G factory default */

/* ---- fix12 additions -------------------------------------------------
 * Side key (labelled "PWR" on the case): GPIO15, firmware-readable,
 * active low with pull-up.  Waveshare's factory firmware for this
 * board reads it in software (their button BSP: example_key = 15,
 * active level 0) with click / double-click / long-press detection.
 * Single click toggles the flight recorder; a double click toggles
 * the Wi-Fi file manager.  Long press is NOT used: this key also
 * feeds the hardware power-latch circuit, so holding it powers the
 * board off (fix12.2).  GPIO15 is otherwise unused here. */
#define PIN_PWR_KEY          15

/* MicroSD slot: SDMMC 1-bit (Waveshare 04_SD_Card example pin map).
 * CLK=GPIO4, CMD=GPIO5, D0=GPIO6.  None of these collide with the
 * QSPI display (9-14), I2C (47/48) or GPS UART (43/44). */
#define PIN_SD_CLK           4
#define PIN_SD_CMD           5
#define PIN_SD_D0            6
#define SD_MOUNT_POINT       "/sdcard"
#define FLIGHT_LOG_DIR       SD_MOUNT_POINT "/flight_logs"

/* Battery voltage sense: ADC2 channel 6 (= GPIO17) behind a x3
 * divider (Waveshare 01_ADC_Test example, curve-fitting calibration).
 * ADC2 is shared with the Wi-Fi radio: reads can fail while Wi-Fi is
 * active, so sampling retries and holds the last good value. */
#define PIN_BAT_ADC          17
#define BAT_ADC_UNIT_NUM     2      /* ADC_UNIT_2 in battery.c */
#define BAT_ADC_CHANNEL_NUM  6      /* ADC_CHANNEL_6 in battery.c */
#define BAT_ADC_DIVIDER      3.0f
