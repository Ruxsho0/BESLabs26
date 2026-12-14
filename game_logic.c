#include "game_logic.h"      // Declares GameLoop(), this file's public entry point
#include "i2c_helper.h"      // I2C3Config() used by main.c, included for consistency
#include "ssd1306.h"         // OLED driver: DrawChar, DrawStr, SetCursor, DisplayClear/Update
#include "tm4c123gh6pm.h"    // Register definitions (GPIO_PORTF_*, etc.)
#include "ustdlib.h"         // urand()/usrand() for randomness, usnprintf() for text formatting

#define GAME_SEED 232484 // You can enter your student code // Seed value so the game isn't identical every run

#define DELAY 500 // Number of busy-wait loop iterations used for switch debounce

#define PF0 0x01 // Bitmask for pin PF0 (SW2)
#define PF3 0x08 // Bitmask for pin PF3 (green LED + buzzer, shared)
#define PF4 0x10 // Bitmask for pin PF4 (SW1)

#define NVIC_ST_RELOAD_R    (*((volatile uint32_t *)0xE000E014)) // SysTick reload value register
#define NVIC_ST_CURRENT_R   (*((volatile uint32_t *)0xE000E018)) // SysTick current count register

#define MIN_SPEED 1 // Slowest a ball can fall, in columns per game tick
#define MAX_SPEED 4 // Fastest a ball can fall, in columns per game tick

#define LANE_MIN 1 // First usable lane (page) for balls/basket
#define LANE_MAX (SSD1306_PAGE_COUNT - 1) // Page 0 is reserved for the score // Last usable lane (page 7)

#define BASKET_COL 110 // Fixed column where the basket sits and catches are checked
#define GROUND_COL 120 // Column at which an uncaught ball counts as "hit the ground"
#define PLAY_AREA_TOP SSD1306_PAGE_HEIGHT // y = 8, just below the score row // Pixel y where the play area begins

#define MAX_SCORE 99 // Score is capped here and never allowed to exceed it
#define BALL_COUNT 5 // "at least 2 balls on the screen" - bump this if you want more // Number of simultaneous balls

#define TONE_RELOAD 7999 // ~1kHz square wave: 16MHz / (2 * 1000) - 1 // SysTick reload value for an audible tone
#define TONE_TICKS  200  // ~100ms at 2000 toggles/sec // How many PF3 toggles the catch tone lasts

#define FRAME_DELAY 200000 // tune this to taste for game speed // Busy-wait iterations between game frames

typedef struct {
    uint8_t column; // "falling" position along the row, 0 .. GROUND_COL // Current horizontal position
    uint8_t page;   // which lane (row) the ball falls in, LANE_MIN..LANE_MAX // Which lane this ball belongs to
    uint8_t speed;  // columns advanced per game tick // How fast this ball moves each frame
} Ball; // One falling ball's full state

volatile uint32_t buzzer_ticks = 0; // remaining buzzer/LED toggles for current tone // Shared between GameLoop and the ISR

/*
    \brief Debounce switches with a short delay.
    \param None
    \return None
*/
void Debounce(void) { // Burns a few CPU cycles so switch contact bounce settles
    for (volatile uint32_t i = DELAY; i > 0; i--) {} // Empty loop, just wastes time
} // End of Debounce

/*
    \brief Short busy-wait that paces the game's frame rate.
    \param None
    \return None
*/
void FrameDelay(void) { // Keeps the game from running faster than it's playable
    for (volatile uint32_t i = FRAME_DELAY; i > 0; i--) {} // Empty loop, just wastes time
} // End of FrameDelay

/*
    \brief Gives a random usigned number in the range.
    \param max Maximum number that can be returned (included)
    \param min Minimum number that can be returned (included)
    \return Random number in the range including both lower and upper limits
*/
uint8_t RandInRange(uint8_t max, uint8_t min) { // Wraps urand() into a usable bounded range
    int rand = urand();  // Get a raw pseudo-random signed integer
    rand *= rand < 0 ? -1 : 1; // Force it positive (urand() can return negative values)
    return rand % (max + 1 - min) + min; // Fold it into [min, max] inclusive
} // End of RandInRange

/*
    \brief Picks a random lane that no other active ball currently occupies.
    \param balls Array of all balls
    \param count Number of balls in the array
    \param self_idx Index of the ball being (re)spawned, excluded from the check
    \return A page number in [LANE_MIN, LANE_MAX] not used by any other ball
*/
uint8_t RandomFreePage(Ball balls[], uint8_t count, uint8_t self_idx) { // Finds a lane nobody else is using
    uint8_t page; // Candidate lane being tried
    bool conflict; // True if the candidate lane is already taken
    do { // Keep trying until a free lane is found
        page = RandInRange(LANE_MAX, LANE_MIN); // Pick a random candidate lane
        conflict = false; // Assume it's free until proven otherwise
        for (uint8_t i = 0; i < count; i++) { // Check every other ball
            if (i != self_idx && balls[i].page == page) { // Skip self, compare lanes
                conflict = true; // Another ball already owns this lane
                break; // No need to keep checking
            }
        }
    } while (conflict); // Retry if a conflict was found
    return page; // Return the confirmed-free lane
} // End of RandomFreePage

/*
    \brief (Re)spawns a ball at column 0 with a fresh random lane and speed.
    \param balls Array of all balls
    \param count Number of balls in the array
    \param idx Index of the ball to spawn
    \return None
*/
void SpawnBall(Ball balls[], uint8_t count, uint8_t idx) { // Resets one ball to a brand new random start
    balls[idx].column = 0; // Always starts at the left edge
    balls[idx].page = RandomFreePage(balls, count, idx); // Pick a lane no other ball is in
    balls[idx].speed = RandInRange(MAX_SPEED, MIN_SPEED); // Pick a random falling speed
} // End of SpawnBall

/*
    \brief Starts a short tone on the buzzer. Since the buzzer shares PF3 with
    the green LED, this also makes the LED flash for the duration of the tone.
    \param None
    \return None
*/
void PlayCatchTone(void) { // Kicks off the catch sound/LED flash asynchronously
    NVIC_ST_CURRENT_R = 0;         // Clear current count so new reload applies cleanly // Avoids a short leftover tick at the old rate
    NVIC_ST_RELOAD_R = TONE_RELOAD; // Switch SysTick to the audible tone frequency
    buzzer_ticks = TONE_TICKS; // Tell the ISR how many toggles to perform
} // End of PlayCatchTone

/*
    \brief SysTick interrupt handler that makes the buzzer pin PF3 output sound.
    \param None
    \return None
    \note To disable handler set RELOAD to 0.
    \note Toggles PF3 for as many ticks as PlayCatchTone() requested, then
    silences itself by zeroing RELOAD - this never blocks the game loop.
*/
void SysTickHandler(void) { // Fires automatically at the current SysTick rate
    if (buzzer_ticks > 0) { // Only do anything if a tone is currently playing
        GPIO_PORTF_DATA_R ^= PF3; // Flip the buzzer/LED pin (creates the square wave)
        buzzer_ticks--; // One toggle used up
        if (buzzer_ticks == 0) { // Was that the last toggle?
            GPIO_PORTF_DATA_R &= ~PF3; // Ensure buzzer/LED end up off // Force the pin low so nothing is left buzzing/lit
            NVIC_ST_RELOAD_R = 0;      // Back to idle, per the note above // Silence SysTick again until the next catch
        }
    }
} // End of SysTickHandler

void GameLoop(void) { // Runs forever: reads input, updates balls, draws the frame
    usrand(GAME_SEED); // Sets the random seed // Makes urand() produce a repeatable sequence each run

    uint8_t score = 0; // Player's current score, starts at zero
    uint8_t basket_page = (LANE_MIN + LANE_MAX) / 2; // start in the middle lane // Basket begins centered

    Ball balls[BALL_COUNT]; // Storage for all active balls
    for (uint8_t i = 0; i < BALL_COUNT; i++) { // Set up each ball before play begins
        SpawnBall(balls, BALL_COUNT, i); // Give it a random lane, speed, and column 0
    }

    bool sw1_prev_pressed = false; // SW1 = PF4, moves basket up // Tracks SW1's last state for edge detection
    bool sw2_prev_pressed = false; // SW2 = PF0, moves basket down // Tracks SW2's last state for edge detection

    char score_str[16]; // Buffer for the formatted "Score: XX" text

    while (true) { // Main game loop, runs once per frame
        // --- Input: edge-detected so a held button only triggers once ---
        bool sw1_pressed = !(GPIO_PORTF_DATA_R & PF4); // active low // True only while SW1 is physically held down
        bool sw2_pressed = !(GPIO_PORTF_DATA_R & PF0); // active low // True only while SW2 is physically held down

        if (sw1_pressed && !sw1_prev_pressed) { // SW1 just went from released to pressed
            if (basket_page > LANE_MIN) { // Don't move past the top lane
                basket_page--; // Move basket up one lane
            }
            Debounce(); // Let the switch's mechanical bounce settle
        }
        if (sw2_pressed && !sw2_prev_pressed) { // SW2 just went from released to pressed
            if (basket_page < LANE_MAX) { // Don't move past the bottom lane
                basket_page++; // Move basket down one lane
            }
            Debounce(); // Let the switch's mechanical bounce settle
        }
        sw1_prev_pressed = sw1_pressed; // Remember this frame's state for next time
        sw2_prev_pressed = sw2_pressed; // Remember this frame's state for next time

        // --- Update each ball's position and check for a catch/miss ---
        for (uint8_t i = 0; i < BALL_COUNT; i++) { // Process every ball this frame
            uint8_t old_column = balls[i].column; // Remember where it was before moving
            balls[i].column += balls[i].speed; // Advance it by its own speed

            // Did the ball cross the basket's column this tick?
            if (old_column < BASKET_COL && balls[i].column >= BASKET_COL) { // Just passed the basket's column
                if (balls[i].page == basket_page) { // Basket is in the same lane as the ball
                    if (score < MAX_SCORE) { // Don't let score exceed the cap
                        score++; // Award a point
                    }
                    PlayCatchTone(); // Trigger the buzzer/LED feedback
                    SpawnBall(balls, BALL_COUNT, i); // new random lane + speed // Caught balls reappear fresh
                }
                // If the page didn't match, it's a miss - the ball just
                // keeps moving on and will reset at the ground below.
            }

            // Reached the ground without being caught
            if (balls[i].column >= GROUND_COL) { // Ball made it past the basket uncaught
                balls[i].column = 0; // same page, same speed (per spec) // Only the column resets, per the requirement
            }
        }

        // --- Draw the frame ---
        SSD1306DisplayClear(); // Wipe the local framebuffer before redrawing

        usnprintf(score_str, sizeof(score_str), "Score: %02u", score); // Format the score as two digits
        SSD1306SetCursor(0, 0); // Place cursor at the top-left for the score text
        SSD1306DrawStr(score_str); // Draw the score text into the framebuffer

        SSD1306DrawVLine(GROUND_COL, PLAY_AREA_TOP, SSD1306_HEIGHT - 1, true); // ground line // Draw the vertical "ground" marker

        SSD1306SetCursor(BASKET_COL, basket_page); // Position cursor at the basket's current spot
        SSD1306DrawChar(']'); // basket // Draw the basket character

        for (uint8_t i = 0; i < BALL_COUNT; i++) { // Draw every ball
            SSD1306SetCursor(balls[i].column, balls[i].page); // Position cursor at this ball's spot
            SSD1306DrawChar('o'); // ball // Draw the ball character
        }

        SSD1306DisplayUpdate(); // Push the framebuffer to the physical screen over I2C

        FrameDelay(); // Wait a bit before the next frame, controls game speed
    }
} // End of GameLoop