#include <stdint.h>
#include <stdbool.h>
#include "tm4c123gh6pm.h"

#include "i2c_helper.h"
#include "ssd1306.h"
#include "game_logic.h"

#define NVIC_ST_CTRL_R      (*((volatile uint32_t *)0xE000E010))
#define NVIC_ST_RELOAD_R    (*((volatile uint32_t *)0xE000E014))
#define NVIC_ST_CURRENT_R   (*((volatile uint32_t *)0xE000E018))
#define NVIC_SYS_PRI3_R     (*((volatile uint32_t *)0xE000ED20))

#define PF0 0x01
#define PF3 0x08
#define PF4 0x10

/*
    \brief Initialisation of the PF0, PF3 and PF4 of the Port F.
    \param None
    \return None
    \note Remember to unlock PortF to make changes.
*/
void PortFInit(void) {
    SYSCTL_RCGC2_R |= SYSCTL_RCGC2_GPIOF;      // 1) Activate clock for Port F
    volatile uint32_t delay = SYSCTL_RCGC2_R;  // Allow time for clock to start

    GPIO_PORTF_LOCK_R = 0x4C4F434B;            // 2) Unlock Port F (PF0 is NMI by default)
    GPIO_PORTF_CR_R |= (PF0 | PF4);            // 3) Allow changes to PF0 and PF4

    GPIO_PORTF_AMSEL_R &= ~(PF0 | PF3 | PF4);  // 4) Disable analog
    GPIO_PORTF_PCTL_R &= ~0x000FF00F;          // 5) PCTL GPIO on PF0, PF3, PF4
    GPIO_PORTF_DIR_R = (GPIO_PORTF_DIR_R & ~(PF0 | PF4)) | PF3; // 6) PF3 out, PF0/PF4 in
    GPIO_PORTF_AFSEL_R &= ~(PF0 | PF3 | PF4);  // 7) Disable alt funct
    GPIO_PORTF_PUR_R |= (PF0 | PF4);           // 8) Internal pull-ups on both switches
    GPIO_PORTF_DEN_R |= (PF0 | PF3 | PF4);     // 9) Enable digital I/O
}

/* 
    \brief Subroutine initializes SysTick periodic interrupts.
    \param None
    \return None
    \note RELOAD should be 0, priority is 0, enable with core clock and interrupts.
    \note RELOAD stays 0 (effectively silent) until the game triggers a catch
    tone - see PlayCatchTone() in game_logic.c.
*/
void SysTickInit(void) {
    NVIC_ST_CTRL_R = 0;              // Disable SysTick during setup
    NVIC_ST_RELOAD_R = 0;            // Idle/silent reload value
    NVIC_ST_CURRENT_R = 0;           // Any write clears current value
    NVIC_SYS_PRI3_R &= 0x1FFFFFFF;   // Priority 0 (highest)
    NVIC_ST_CTRL_R = 0x07;           // Enable, interrupts, core clock
}

int main(void) {
    PortFInit();   // SW1 and SW2 switch, PF3 Green LED + connected Buzzer
    SysTickInit();
    I2C3Config();
    SSD1306DisplayInit();
    GameLoop();
}