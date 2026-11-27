/*
    Lab11 - ADC, slide potentiometer

    Complete main function, ConvertDistance, SysTickHandler
    NVIC_ST_RELOAD and initialization in adc.c. In the main function choose either
    UART or OLED.
*/

#include "verify.h"
#include "i2c_helper.h"
#include "ssd1306.h"
#include "adc.h"

#define NVIC_ST_CTRL_R          (*((volatile uint32_t *)0xE000E010))
#define NVIC_ST_RELOAD_R        (*((volatile uint32_t *)0xE000E014))
#define NVIC_ST_CURRENT_R       (*((volatile uint32_t *)0xE000E018))
#define NVIC_SYS_PRI3_R         (*((volatile uint32_t *)0xE000ED20))

// Calibration 
#define A 1751
#define B 0

#define DISTANCE_LEN 8

void ConvertDistance(uint32_t num);
void SysTickInit(void);
void SysTickHandler(void);
void ConfigureDisplay(void);
void OLEDprint(const char* unit, const char* str);

char str[DISTANCE_LEN + 1]; // + 1 for '\0'
uint32_t distance;
volatile uint32_t flag = 0; // mailbox flag: 1 = new data ready

int main(void) {
    ADC0Init();
    SysTickInit();
    ConfigureDisplay(); // Comment out if using UART
    BESGrader();
    while (true) {
        if (flag) {
            ConvertDistance(distance);
            UARTprintf("Distance ~ %s\n", str); // Comment out if using display
            SSD1306DisplayClear(); // Comment out if using UART
            OLEDprint("Distance ~ ", str); // Comment out if using UART
            SSD1306DisplayUpdate(); // Comment out if using UART
            flag = 0;
        }
    }
}

/*
    \brief Converts the decimal number to a formatted distance string.
*/
void ConvertDistance(uint32_t num) {
    uint32_t whole;
    uint32_t frac;

    if (num > 9999) {
        str[0] = '*';
        str[1] = '.';
        str[2] = '*';
        str[3] = '*';
        str[4] = '*';
        str[5] = ' ';
        str[6] = 'c';
        str[7] = 'm';
        str[8] = '\0';
        return;
    }

    whole = num / 1000;
    frac  = num % 1000;

    str[0] = '0' + whole;
    str[1] = '.';
    str[2] = '0' + (frac / 100) % 10;
    str[3] = '0' + (frac / 10)  % 10;
    str[4] = '0' + frac % 10;
    str[5] = ' ';
    str[6] = 'c';
    str[7] = 'm';
    str[8] = '\0';
}

/* 
    \brief Subroutine initializes SysTick periodic interrupts.
    \note Initialize SysTick interrupts to trigger at 40 Hz, 25 ms.
*/
void SysTickInit(void) {
    NVIC_ST_CTRL_R = 0;                 // disable SysTick during setup
    NVIC_ST_RELOAD_R = 400000 - 1;      // 40Hz @ 16MHz: 16e6 * 0.025 = 400000
    NVIC_ST_CURRENT_R = 0;              // any write to current clears it
    NVIC_SYS_PRI3_R = (NVIC_SYS_PRI3_R & 0x1FFFFFFF) | 0x40000000; // priority 2        
    NVIC_ST_CTRL_R = 0x07;              // enable SysTick with core clock and interrupts
}

/*
    \brief Collects a 12-bit ADC sample, converts to distance, stores in mailbox.
    \note Handler executes every 25 ms.
*/
void SysTickHandler(void) {
    uint32_t adc_data = ADC0In();           // 12-bit sample
    distance = A * adc_data / 1024 + B;     // calibrate to 0.001 cm units
    flag = 1;                               // signal new data ready
}

void ConfigureDisplay(void) {
    I2C3Config();
    SSD1306DisplayInit();
}

void OLEDprint(const char* unit, const char* str_distance) {
    SSD1306SetCursor(0, 0);
    SSD1306DrawStr(unit);
    SSD1306DrawStr(str_distance);
}