#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/adc.h"

#define SPI_PORT spi0
#define PIN_CS   17
#define PIN_SCK  18
#define PIN_MOSI 19
#define PIN_RES  20
#define PIN_DC   22
#define PIN_SW   15

static uint8_t fb[128 * 8]; // 1024-byte framebuffer (8 pages x 128 columns)

typedef struct {
    char ch;
    uint8_t cols[5];
} glyph_t;

typedef struct {
    uint8_t gx;
    uint8_t gy;
} Body;

typedef struct {
    uint8_t snake_length;
    uint8_t direction;
    Body cells[16*8];
    Body apple_pos;
} Snake;


static const glyph_t font5x7[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {':', {0x00, 0x36, 0x36, 0x00, 0x00}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x62, 0x51, 0x49, 0x49, 0x46}},
    {'3', {0x22, 0x41, 0x49, 0x49, 0x36}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {'A', {0x7C, 0x12, 0x11, 0x12, 0x7C}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x00, 0x41, 0x7F, 0x41, 0x00}},
    {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}},
    {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}}
};

static const uint8_t SPRITE_HEAD[8]  = { 0x7E, 0xFF, 0xC3, 0xC3, 0xC3, 0xC3, 0xFF, 0x7E }; // Hollow square
static const uint8_t SPRITE_BODY[8]  = { 0x00, 0x3C, 0x7E, 0x7E, 0x7E, 0x7E, 0x3C, 0x00 }; // Solid block with 1px gap
static const uint8_t SPRITE_APPLE[8] = { 0x18, 0x3C, 0x7E, 0xFF, 0xFF, 0x7E, 0x3C, 0x18 }; // Diamond
static const uint8_t SPRITE_EMPTY[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }; // empty sprite

static void fb_draw_tile8(uint8_t *fb, uint8_t gx, uint8_t gy, const uint8_t sprite[8]) {
    if (gx >= 16 || gy >= 8) {
        return;
    }

    uint16_t offset = gx*8 + gy*128;  // convert the 2D cordinates to arrive at the exact index in the 1d array
    for (uint8_t i = 0; i < 8; i++) {
        fb[offset + i] = sprite[i];
    }
}

static const uint8_t *lookup_glyph(char c) {
    for (size_t i = 0; i < sizeof(font5x7) / sizeof(font5x7[0]); i++) {
        if (font5x7[i].ch == c) return font5x7[i].cols;
    }
    return font5x7[0].cols;
}

static void fb_draw_char(uint8_t page, uint8_t x, char c) {
    if (page >= 8 || x > 122) return;
    const uint8_t *cols = lookup_glyph(c);
    uint16_t offset = (uint16_t)page * 128 + x;
    for (uint8_t i = 0; i < 5; i++) {
        fb[offset + i] = cols[i];
    }
    fb[offset + 5] = 0x00;
}

static void fb_draw_str(uint8_t page, uint8_t x, const char *str) {
    while (*str && x <= 122) {
        fb_draw_char(page, x, *str++);
        x += 6;
    }
}

static void oled_cmd(uint8_t cmd) {
    gpio_put(PIN_DC, 0);
    gpio_put(PIN_CS, 0);
    spi_write_blocking(SPI_PORT, &cmd, 1);
    gpio_put(PIN_CS, 1);
}

static void oled_flush(void) {
    for (uint8_t page = 0; page < 8; page++) {
        oled_cmd(0xB0 | page);
        oled_cmd(0x00);
        oled_cmd(0x10);
        gpio_put(PIN_DC, 1);
        gpio_put(PIN_CS, 0);
        spi_write_blocking(SPI_PORT, &fb[page * 128], 128);
        gpio_put(PIN_CS, 1);
    }
}

static bool is_snake_collided(Snake *s) {
    if(s == NULL){
        return false;
    }

    // check if the snake hit itself
    uint8_t head_x, head_y;
    head_x = s->cells[0].gx;
    head_y = s->cells[0].gy;

    for(uint8_t i = 1; i < s->snake_length; i++) {
        if(s->cells[i].gx == head_x && s->cells[i].gy == head_y){
            return true;
        }
    }

    // if the snake hit any wall
    if (head_x > 15 || head_y > 7) {
        return true;
    }

    return false;
}

static uint32_t randomu32(void) {
    static uint32_t initial_state = 123456789;
    uint32_t x = initial_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    initial_state = x;
    return x;
}

static bool snake_occupied(Snake *s, uint32_t ax, uint32_t ay){
    if (s == NULL) return false;

    if (ax >= 16 || ay >= 8){
        return false;
    }

    for (uint8_t i = 0; i < s->snake_length; i++){
        if(s->cells[i].gx == ax && s->cells[i].gy == ay) {
            return true;
        }
    }

    return false;
}

static bool is_apple_eaten(Snake *s) {
    if (s == NULL) {
        return false;
    }

    if(s->cells[0].gx == s->apple_pos.gx && s->cells[0].gy == s->apple_pos.gy) {
        return true;
    }

    return false;
}

static void set_apple_position(Snake *s) {
    if (s == NULL) {
        return;
    }

    uint32_t ax = randomu32() % 16;
    uint32_t ay = randomu32() % 8;

    while(snake_occupied(s, ax, ay)){
     ax = randomu32() % 16;
     ay = randomu32() % 8;

    }
   // fb_draw_tile8(fb, s->apple_pos.gx, s->apple_pos.gy, SPRITE_EMPTY); // erase the old position
    s->apple_pos = (Body){.gx = ax, .gy = ay};
}

static void move_body(Snake *s, Body next_pos) {
    if (s == NULL) {
        return;
    }

    Body curr_pos;
    for(uint8_t i = 0; i < s->snake_length; i ++) {
        curr_pos = s->cells[i];
        s->cells[i] = next_pos;
        next_pos = curr_pos;
    }
}

static uint8_t get_joystick_dir (uint8_t *pressed) {

        adc_select_input(0);
        uint16_t raw_x = adc_read();
        adc_select_input(1);
        uint16_t raw_y = adc_read();

        bool is_pressed = gpio_get(PIN_SW);
        uint8_t dir = 'N';

        if (raw_y < 100) {
            dir = 'U';
        } else if (raw_y >= 3500) {
            dir = 'D';
        } else if (raw_x < 100) {
            dir = 'L';
        } else if (raw_x >= 3500) {
            dir = 'R';
        }

        *pressed = is_pressed;
        return dir;
}

static void add_snake_body(Snake *s) {
    if (s == NULL) {
        return;
    }

    if (s->snake_length > 0) {
        uint8_t dir = s->direction;
        Body new_tail = s->cells[s->snake_length - 1];

        switch(dir) {
            case 'R':
                new_tail.gx -= 1;
                break;
            case 'L':
                new_tail.gx += 1;
                break;
            case 'U':
                new_tail.gy += 1;
                break;
            case 'D':
                new_tail.gy -= 1;
                break;
        }

        s->snake_length += 1;
        s->cells[s->snake_length - 1] = new_tail;
        //fb_draw_tile8(fb, new_tail.gx, new_tail.gy, SPRITE_BODY);
    }
}

static void move_snake(Snake *s) {
    if (s == NULL) {
        return;
    }

    uint8_t dir = s->direction;
    Body curr_head = s->cells[0];
    Body new_head = curr_head;
    switch(dir) {
        case 'R':
            new_head.gx += 1;
            break;
        case 'L':
            new_head.gx -= 1;
            break;
        case 'U':
            new_head.gy -= 1;
            break;
        case 'D':
            new_head.gy += 1;
            break;
    }

    move_body(s, new_head);


    // check if snake ate the apple
    if(is_apple_eaten(s)) {
        set_apple_position(s);
        add_snake_body(s);
    }
}


// cleans up the fb and inits the snake head and body and draws the first frame of the game
static void init_snake_fb(Snake *s, uint8_t *fb){
    s->cells[0] = (Body){
        .gx = 6,
        .gy = 3
    };

    fb_draw_tile8(fb, 6, 3, SPRITE_HEAD);
    s->direction = 'R';
    s->snake_length = 1;
    s->apple_pos = (Body){.gx = 16, .gy = 8}; // Just a default position
    set_apple_position(s);
    fb_draw_tile8(fb, s->apple_pos.gx, s->apple_pos.gy, SPRITE_APPLE);
    oled_flush();
}

static void draw_game_frame(Snake *s) {
    if (s == NULL) {
        return;
    }

    memset(fb, 0x00, sizeof(fb));
    for (uint8_t i = 0; i < s->snake_length; i++) {
        if (i == 0) {
            fb_draw_tile8(fb, s->cells[i].gx, s->cells[i].gy, SPRITE_HEAD);
        } else {
            fb_draw_tile8(fb, s->cells[i].gx, s->cells[i].gy, SPRITE_BODY);
        }
    }
    fb_draw_tile8(fb, s->apple_pos.gx, s->apple_pos.gy, SPRITE_APPLE);
}

static bool is_opposite(uint8_t a, uint8_t b) {
    return (a == 'R' && b == 'L') ||
           (a == 'L' && b == 'R') ||
           (a == 'U' && b == 'D') ||
           (a == 'D' && b == 'U');
}

static void game_loop(Snake *s) {
    if (s == NULL) {
        return;
    }

    uint8_t bttn_pressed;
    uint8_t pending_dir = s->direction;
    absolute_time_t next_tick = make_timeout_time_ms(300);
    while(1) {
        if (s->snake_length >= 127) {
            return;
        }
        uint8_t new_dir;
        new_dir = get_joystick_dir(&bttn_pressed);
        if(new_dir != 'N' && !is_opposite(new_dir, s->direction)) {
            pending_dir = new_dir;
        }
        if (time_reached(next_tick)) {
            next_tick = make_timeout_time_ms(300);
            s->direction = pending_dir;
            move_snake(s);
            if (is_snake_collided(s)) {
                return;
            }
            draw_game_frame(s);
            oled_flush();
        }
        sleep_ms(10);
    }
}

int main(void) {
    spi_init(SPI_PORT, 1000*1000);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    adc_init();
    adc_gpio_init(26); // GP26 -> ADC0 (VRX)
    adc_gpio_init(27); // GP27 -> ADC1 (VRY)

    gpio_init(PIN_SW);
    gpio_set_dir(PIN_SW, GPIO_IN);
    gpio_pull_up(PIN_SW);


    gpio_init(PIN_CS);  gpio_set_dir(PIN_CS, GPIO_OUT);  gpio_put(PIN_CS, 1);
    gpio_init(PIN_DC);  gpio_set_dir(PIN_DC, GPIO_OUT);  gpio_put(PIN_DC, 0);
    gpio_init(PIN_RES); gpio_set_dir(PIN_RES, GPIO_OUT);

    gpio_put(PIN_RES, 0); sleep_ms(50);
    gpio_put(PIN_RES, 1); sleep_ms(50);

    const uint8_t init[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0xCF,
        0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    for (size_t i = 0; i < sizeof(init); i++) oled_cmd(init[i]);

   // uint32_t tick = 0;
   // char line[22];

    while (1) {
        Snake snake = {0};
        memset(fb, 0x00, sizeof(fb));
        init_snake_fb(&snake, fb);
        game_loop(&snake);
        memset(fb, 0x00, sizeof(fb)); // clear the ram
        fb_draw_str(3, 25, "GAME OVER BRO");
        oled_flush();
        sleep_ms(2000);
    }
}