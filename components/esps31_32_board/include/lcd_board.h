#pragma once

/*
 * Board: ESPS31-32-DevKit v1.0 (ESP32-S31)
 * Module: ESPS31-32
 * Panel: 华星 4.96" 480x854 TDDI, Sitronix ST7102, RGB + 3-wire SPI (SPI9)
 *
 * Mapping taken from ESPS31-32_DevKit_v1.0.SchDoc:
 *
 *  RGB565 (16-bit) -> panel pins      esp_lcd data index
 *  IO57 -> B3  (panel's blue LSB)     DATA0
 *  IO7  -> B4                         DATA1
 *  IO5  -> B5                         DATA2
 *  IO6  -> B6                         DATA3
 *  IO8  -> B7  (panel's blue MSB)     DATA4
 *  IO51 -> G2                         DATA5
 *  IO52 -> G3                         DATA6
 *  IO53 -> G4                         DATA7
 *  IO54 -> G5                         DATA8
 *  IO55 -> G6                         DATA9
 *  IO56 -> G7                         DATA10
 *  IO36 -> R3                         DATA11
 *  IO35 -> R4                         DATA12
 *  IO34 -> R5                         DATA13
 *  IO33 -> R6                         DATA14
 *  IO50 -> R7                         DATA15
 *
 *  PCLK=IO43  DE=IO44  HSYNC=IO42  VSYNC=IO40  RST=IO9
 *  LCD 3-wire SPI: SDA=IO0  SCL=IO1  CS=IO61   (SDO=IO60 for register readback)
 *  Backlight enable (LP3321 boost EN): IO37
 *  Touch (6-pin FPC): SDA=IO0 SCL=IO1 RST=IO9 INT=IO38
 */

#define LCD_H_RES 480
#define LCD_V_RES 854

/* RGB565 data bus, index 0 = LSB (B3) .. 15 = MSB (R7). */
#define LCD_PIN_DATA0  57 /* B3 */
#define LCD_PIN_DATA1  7  /* B4 */
#define LCD_PIN_DATA2  5  /* B5 */
#define LCD_PIN_DATA3  6  /* B6 */
#define LCD_PIN_DATA4  8  /* B7 */
#define LCD_PIN_DATA5  51 /* G2 */
#define LCD_PIN_DATA6  52 /* G3 */
#define LCD_PIN_DATA7  53 /* G4 */
#define LCD_PIN_DATA8  54 /* G5 */
#define LCD_PIN_DATA9  55 /* G6 */
#define LCD_PIN_DATA10 56 /* G7 */
#define LCD_PIN_DATA11 36 /* R3 */
#define LCD_PIN_DATA12 35 /* R4 */
#define LCD_PIN_DATA13 34 /* R5 */
#define LCD_PIN_DATA14 33 /* R6 */
#define LCD_PIN_DATA15 50 /* R7 */

#define LCD_PIN_VSYNC 40
#define LCD_PIN_HSYNC 42
#define LCD_PIN_DE 44
#define LCD_PIN_PCLK 43

#define LCD_PIN_RST 9
#define LCD_PIN_BL 37

#define LCD_PIN_SPI_SDA 0
#define LCD_PIN_SPI_SCL 1
#define LCD_PIN_SPI_CS 61
#define LCD_PIN_SPI_SDO 60 /* panel SPI_SDO */

/* Touch interrupt */
#define LCD_PIN_TP_INT 38

/* DVP camera (JP1) */
#define CAM_PIN_SDA   LCD_PIN_SPI_SDA
#define CAM_PIN_SCL   LCD_PIN_SPI_SCL
#define CAM_PIN_D0    13
#define CAM_PIN_D1    11
#define CAM_PIN_D2    10
#define CAM_PIN_D3    12
#define CAM_PIN_D4    15
#define CAM_PIN_D5    17
#define CAM_PIN_D6    18
#define CAM_PIN_D7    4
#define CAM_PIN_PCLK  16
#define CAM_PIN_VSYNC 2
#define CAM_PIN_DE    3
#define CAM_PIN_XCLK  19

/* ES8311 and amplifier */
#define AUDIO_MCLK_IO   49
#define AUDIO_BCLK_IO   48
#define AUDIO_WS_IO     46
#define AUDIO_DOUT_IO   47
#define AUDIO_DIN_IO    45
#define AUDIO_AMP_EN_IO 39

/* SDMMC slot 0, fixed IOMUX, active-low power */
#define SD_PWR_EN_IO 14
#define SD_CLK_IO    24
#define SD_CMD_IO    25
#define SD_DATA0_IO  20
#define SD_DATA1_IO  21
#define SD_DATA2_IO  22
#define SD_DATA3_IO  23
