/* FM1 Link test - checks that the TrimUI Brick can send MIDI to the M-VAVE FM-1
 * (Tonitor firmware) over USB, and plays slow test notes on Tonitor track 1. */
#include <SDL.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <ctype.h>
#include <math.h>
#include "midi.h"

#define W 512
#define H 384

enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y,
       B_L1, B_R1, B_L2, B_R2, B_START, B_SELECT, B_MENU, B_COUNT };
static const char *BNAME[B_COUNT] = { "up","down","left","right","a","b","x","y",
                                      "l1","r1","l2","r2","start","select","menu" };

static volatile int running = 1;
static int held[B_COUNT];
static int nintendo_labels = 1;
static int raw_btn[B_COUNT];
static int raw_l2_axis = 2, raw_r2_axis = 5;

/* ---------- test state ---------- */
static const int SCALE[] = { 0, 2, 4, 7, 9, 12, 14, 16, 19, 21, 24 };   /* major pentatonic */
#define NSCALE (int)(sizeof(SCALE) / sizeof(SCALE[0]))
static const int BASE = 48;                       /* C3 */
static const int CCS[] = { 16, 17, 18, 19, 74, 91, 92 };
static const char *CCNAMES[] = { "macro 1", "macro 2", "macro 3", "macro 4", "filter", "reverb send", "delay send" };
#define NCCS 7

static int track = 1;          /* 1-6 = Tonitor tracks */
static int degree = 0;         /* index into SCALE for the A button */
static int manual_note = -1, manual_ch = 1;   /* note held by A, or -1 */
static int autoplay = 1;
static float auto_timer = 1.5f;
static int sweep_on = 0, sweep_cc = 0, sweep_last = -1;
static float sweep_ph = 0.f;
static float flash = 0.f;      /* note-sent glow */
static char last_in[64] = "-";
static char status_msg[64] = "";
static int sent_ok_once = 0;

typedef struct { int ch, note; float off_t; } Pending;
static Pending pend[16];

static void on_signal(int s) { (void)s; running = 0; }

static void load_config(void)
{
    int def[B_COUNT] = { -1, -1, -1, -1, 1, 0, 3, 2, 4, 5, -1, -1, 7, 6, 8 };
    memcpy(raw_btn, def, sizeof(def));
    FILE *f = fopen("controls.cfg", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char k[32], v[32];
        if (line[0] == '#' || sscanf(line, " %31[^= ] = %31s", k, v) != 2) continue;
        if (!strcmp(k, "labels")) nintendo_labels = !strcmp(v, "nintendo");
        else if (!strcmp(k, "raw_l2_axis")) raw_l2_axis = atoi(v);
        else if (!strcmp(k, "raw_r2_axis")) raw_r2_axis = atoi(v);
        else if (!strncmp(k, "raw_", 4))
            for (int i = 0; i < B_COUNT; i++) if (!strcmp(k + 4, BNAME[i])) raw_btn[i] = atoi(v);
    }
    fclose(f);
}

/* ---------- MIDI helpers ---------- */

static void play_note(int ch, int note, int vel, float now, float len)
{
    midi_note_on(ch, note, vel);
    if (!midi_is_open()) return;
    sent_ok_once = 1;
    flash = 1.f;
    for (int i = 0; i < 16; i++)
        if (pend[i].note < 0) { pend[i].ch = ch; pend[i].note = note; pend[i].off_t = now + len; return; }
    midi_note_off(ch, note);   /* table full: stop at once */
}

static void release_pending(float now, int all)
{
    for (int i = 0; i < 16; i++)
        if (pend[i].note >= 0 && (all || now >= pend[i].off_t)) {
            midi_note_off(pend[i].ch, pend[i].note);
            pend[i].note = -1;
        }
}

static float rescan_timer = 0.f;
static void try_connect(void)
{
    MidiPort ports[8];
    int n = midi_scan(ports, 8);
    static int last_n = -1;
    if (n != last_n) {
        printf("scan: %d MIDI port(s)\n", n);
        for (int i = 0; i < n; i++) printf("  %s  %s\n", ports[i].path, ports[i].name);
        last_n = n;
    }
    if (n > 0 && midi_open(&ports[0])) {
        snprintf(status_msg, sizeof(status_msg), "connected");
        midi_all_off();
    }
}

/* ---------- input ---------- */

static void press(int b, float now)
{
    if (b < 0 || b >= B_COUNT || held[b]) return;
    held[b] = 1;
    if (held[B_SELECT] && held[B_START]) { running = 0; return; }
    switch (b) {
    case B_UP:    track = track == 1 ? 6 : track - 1; break;
    case B_DOWN:  track = track == 6 ? 1 : track + 1; break;
    case B_LEFT:  if (degree > 0) degree--; break;
    case B_RIGHT: if (degree < NSCALE - 1) degree++; break;
    case B_A:
        manual_note = BASE + SCALE[degree]; manual_ch = track;
        midi_note_on(track, manual_note, 100);
        if (midi_is_open()) { flash = 1.f; sent_ok_once = 1; }
        break;
    case B_B:
        release_pending(now, 1);
        midi_all_off();
        break;
    case B_X: sweep_on = !sweep_on; sweep_last = -1; break;
    case B_Y: sweep_cc = (sweep_cc + 1) % NCCS; sweep_last = -1; break;
    case B_L1: midi_close(); snprintf(status_msg, sizeof(status_msg), "rescanning"); rescan_timer = 0.f; break;
    case B_START: autoplay = !autoplay; auto_timer = 0.5f; break;
    }
}

static void release(int b)
{
    if (b < 0 || b >= B_COUNT || !held[b]) return;
    held[b] = 0;
    if (b == B_A && manual_note >= 0) { midi_note_off(manual_ch, manual_note); manual_note = -1; }
}

static int swap_label(int b)
{
    if (!nintendo_labels) return b;
    switch (b) { case B_A: return B_B; case B_B: return B_A; case B_X: return B_Y; case B_Y: return B_X; }
    return b;
}

static int key_to_btn(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: return B_UP;   case SDLK_DOWN: return B_DOWN;
    case SDLK_LEFT: return B_LEFT; case SDLK_RIGHT: return B_RIGHT;
    case SDLK_z: return B_A; case SDLK_x: return B_B; case SDLK_a: return B_X; case SDLK_s: return B_Y;
    case SDLK_q: return B_L1; case SDLK_w: return B_R1;
    case SDLK_RETURN: return B_START; case SDLK_BACKSPACE: return B_SELECT;
    case SDLK_ESCAPE: running = 0; return -1;
    }
    return -1;
}

static int cbutton_to_btn(int cb)
{
    switch (cb) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return B_UP;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return B_DOWN;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return B_LEFT;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return B_RIGHT;
    case SDL_CONTROLLER_BUTTON_A: return swap_label(B_A);
    case SDL_CONTROLLER_BUTTON_B: return swap_label(B_B);
    case SDL_CONTROLLER_BUTTON_X: return swap_label(B_X);
    case SDL_CONTROLLER_BUTTON_Y: return swap_label(B_Y);
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return B_L1;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return B_R1;
    case SDL_CONTROLLER_BUTTON_START: return B_START;
    case SDL_CONTROLLER_BUTTON_BACK: return B_SELECT;
    case SDL_CONTROLLER_BUTTON_GUIDE: return B_MENU;
    }
    return -1;
}

/* ---------- drawing: 5x7 font into a small framebuffer ---------- */

static uint32_t *FB;

static void px(int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < W && y < H) FB[y * W + x] = c; }

static uint32_t rgb(float r, float g, float b)
{
    int R = (int)(r * 255), G = (int)(g * 255), B = (int)(b * 255);
    if (R > 255) R = 255;
    if (G > 255) G = 255;
    if (B > 255) B = 255;
    return 0xFF000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
}

static const unsigned char *glyph(char c)
{
    static const unsigned char SP[5] = {0, 0, 0, 0, 0};
    static const unsigned char AZ[26][5] = {
        {0x7C,0x12,0x11,0x12,0x7C},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
        {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
        {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
        {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
        {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
        {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
        {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
        {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43}};
    static const unsigned char D[10][5] = {
        {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
        {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
        {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
        {0x06,0x49,0x49,0x29,0x1E}};
    static const unsigned char HASH[5] = {0x14,0x7F,0x14,0x7F,0x14}, PCT[5] = {0x23,0x13,0x08,0x64,0x62};
    static const unsigned char DASH[5] = {0x08,0x08,0x08,0x08,0x08}, DOT[5] = {0x00,0x60,0x60,0x00,0x00};
    static const unsigned char COL[5]  = {0x00,0x36,0x36,0x00,0x00}, SLH[5] = {0x20,0x10,0x08,0x04,0x02};
    static const unsigned char PLS[5]  = {0x08,0x08,0x3E,0x08,0x08}, LP[5]  = {0x00,0x1C,0x22,0x41,0x00};
    static const unsigned char RP[5]   = {0x00,0x41,0x22,0x1C,0x00}, EX[5]  = {0x00,0x00,0x5F,0x00,0x00};
    static const unsigned char CM[5]   = {0x00,0x50,0x30,0x00,0x00}, GT[5]  = {0x00,0x41,0x22,0x14,0x08};
    static const unsigned char LT[5]   = {0x08,0x14,0x22,0x41,0x00}, EQ[5]  = {0x14,0x14,0x14,0x14,0x14};
    static const unsigned char US[5]   = {0x40,0x40,0x40,0x40,0x40};
    c = (char)toupper((unsigned char)c);
    if (c >= 'A' && c <= 'Z') return AZ[c - 'A'];
    if (c >= '0' && c <= '9') return D[c - '0'];
    switch (c) {
    case '#': return HASH; case '%': return PCT; case '-': return DASH; case '.': return DOT;
    case ':': return COL;  case '/': return SLH; case '+': return PLS;  case '(': return LP;
    case ')': return RP;   case '!': return EX;  case ',': return CM;   case '>': return GT;
    case '<': return LT;   case '=': return EQ;  case '_': return US;
    }
    return SP;
}

static void text(int x, int y, int scale, uint32_t c, const char *fmt, ...)
{
    char s[128];
    va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof(s), fmt, ap); va_end(ap);
    for (char *p = s; *p; p++, x += 6 * scale) {
        const unsigned char *gl = glyph(*p);
        for (int cx = 0; cx < 5; cx++)
            for (int cy = 0; cy < 7; cy++)
                if (gl[cx] & (1 << cy))
                    for (int dy = 0; dy < scale; dy++)
                        for (int dx = 0; dx < scale; dx++)
                            px(x + cx * scale + dx, y + cy * scale + dy, c);
    }
}

static void draw(float t)
{
    uint32_t bg = rgb(0.04f, 0.05f, 0.08f);
    for (int i = 0; i < W * H; i++) FB[i] = bg;

    uint32_t dim = rgb(0.45f, 0.5f, 0.6f), hi = rgb(0.85f, 0.88f, 0.95f);
    uint32_t ok = rgb(0.45f, 0.95f, 0.6f), warn = rgb(1.f, 0.75f, 0.3f);

    text(20, 16, 3, hi, "FM1 LINK TEST");

    /* connection light */
    int conn = midi_is_open();
    float pulse = conn ? 0.6f + 0.4f * flash : 0.4f + 0.3f * sinf(t * 3.f);
    uint32_t lc = conn ? rgb(0.3f * pulse, 1.f * pulse, 0.5f * pulse) : rgb(1.f * pulse, 0.6f * pulse, 0.2f * pulse);
    for (int y = -9; y <= 9; y++) for (int x = -9; x <= 9; x++) if (x * x + y * y <= 81) px(470 + x, 26 + y, lc);

    if (conn) {
        text(20, 60, 2, ok, "CONNECTED");
        text(20, 84, 1, dim, "%s", midi_port()->name);
        text(20, 96, 1, dim, "%s", midi_port()->path);
    } else {
        text(20, 60, 2, warn, "LOOKING FOR FM-1...");
        text(20, 84, 1, dim, "plug the FM-1 into the brick with a usb-c data cable");
        text(20, 96, 1, dim, "it is checked every 2 seconds");
    }

    int y = 126;
    text(20, y, 2, hi, "TRACK %d", track);              y += 24;
    text(20, y, 1, dim, "auto notes: %s", autoplay ? "on (one every few seconds)" : "off"); y += 14;
    text(20, y, 1, dim, "a button note: %d", BASE + SCALE[degree]); y += 14;
    text(20, y, 1, dim, "knob sweep: %s  cc%d %s", sweep_on ? "on" : "off", CCS[sweep_cc], CCNAMES[sweep_cc]);
    if (sweep_on && sweep_last >= 0) {
        int bw = sweep_last * 200 / 127;
        for (int yy = 0; yy < 6; yy++) for (int xx = 0; xx < 200; xx++) px(300 + xx, y + yy, xx < bw ? ok : rgb(0.12f, 0.14f, 0.2f));
    }
    y += 22;
    text(20, y, 1, dim, "last sent:     %s", midi_last_sent()); y += 14;
    text(20, y, 1, dim, "last received: %s", last_in);          y += 14;
    if (sent_ok_once && conn) text(20, y, 1, ok, "notes are going out - you should hear them on the fm-1");
    y += 26;

    const char *help[] = {
        "a (hold)       play a note on this track",
        "left/right     change the a button note",
        "up/down        choose tonitor track 1-6",
        "x              knob sweep on/off",
        "y              choose which knob to sweep",
        "start          auto notes on/off",
        "b              stop all notes",
        "l1             rescan for the fm-1",
        "select+start   quit",
    };
    for (int i = 0; i < 9; i++) text(20, y + i * 12, 1, i % 2 ? dim : rgb(0.6f, 0.65f, 0.75f), "%s", help[i]);
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    setvbuf(stdout, NULL, _IOLBF, 0);
    srand((unsigned)SDL_GetPerformanceCounter());
    for (int i = 0; i < 16; i++) pend[i].note = -1;

    printf("FM1 Link test v1\n");
    load_config();
    midi_diagnostics();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");
    SDL_Window *win = SDL_CreateWindow("FM1 Link", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                       1024, 768, SDL_WINDOW_FULLSCREEN_DESKTOP);
    if (!win) win = SDL_CreateWindow("FM1 Link", 0, 0, 1024, 768, 0);
    if (!win) { printf("window failed: %s\n", SDL_GetError()); return 1; }
    SDL_ShowCursor(SDL_DISABLE);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { printf("renderer failed: %s\n", SDL_GetError()); return 1; }
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);

    SDL_GameController *pad = NULL;
    SDL_Joystick *joy = NULL;
    printf("joysticks: %d\n", SDL_NumJoysticks());
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        printf("  %d: %s (mapped: %s)\n", i, SDL_JoystickNameForIndex(i), SDL_IsGameController(i) ? "yes" : "no");
        if (!pad && !joy) {
            if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i);
            else joy = SDL_JoystickOpen(i);
        }
    }

    FB = malloc(W * H * 4);
    Uint32 t0 = SDL_GetTicks(), last = t0;
    unsigned char inbuf[64];

    while (running) {
        Uint32 nowms = SDL_GetTicks();
        float dt = (nowms - last) / 1000.f;
        last = nowms;
        float now = (nowms - t0) / 1000.f;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_KEYDOWN: if (!e.key.repeat) press(key_to_btn(e.key.keysym.sym), now); break;
            case SDL_KEYUP: release(key_to_btn(e.key.keysym.sym)); break;
            case SDL_CONTROLLERBUTTONDOWN:
                printf("pad button %d down\n", e.cbutton.button);
                press(cbutton_to_btn(e.cbutton.button), now); break;
            case SDL_CONTROLLERBUTTONUP: release(cbutton_to_btn(e.cbutton.button)); break;
            case SDL_JOYBUTTONDOWN:
            case SDL_JOYBUTTONUP:
                if (pad) break;
                if (e.type == SDL_JOYBUTTONDOWN) printf("raw button %d down\n", e.jbutton.button);
                for (int b = 0; b < B_COUNT; b++)
                    if (raw_btn[b] == e.jbutton.button) {
                        if (e.type == SDL_JOYBUTTONDOWN) press(b, now); else release(b);
                    }
                break;
            case SDL_JOYHATMOTION:
                if (pad) break;
                {
                    Uint8 v = e.jhat.value;
                    int want[4] = { !!(v & SDL_HAT_UP), !!(v & SDL_HAT_DOWN), !!(v & SDL_HAT_LEFT), !!(v & SDL_HAT_RIGHT) };
                    for (int i = 0; i < 4; i++) {
                        if (want[i] && !held[B_UP + i]) press(B_UP + i, now);
                        if (!want[i] && held[B_UP + i]) release(B_UP + i);
                    }
                }
                break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!pad) { pad = SDL_GameControllerOpen(e.cdevice.which); if (pad && joy) { SDL_JoystickClose(joy); joy = NULL; } }
                break;
            }
        }

        /* connect / reconnect */
        if (!midi_is_open()) {
            rescan_timer -= dt;
            if (rescan_timer <= 0.f) { rescan_timer = 2.f; try_connect(); }
        }

        /* incoming MIDI (Tonitor only sends if MIDI send is turned on) */
        int n = midi_read(inbuf, sizeof(inbuf));
        if (n > 0) {
            char *p = last_in; int room = sizeof(last_in);
            for (int i = 0; i < n && room > 3; i++) { int w = snprintf(p, room, "%02X ", inbuf[i]); p += w; room -= w; }
            printf("received %s\n", last_in);
        }

        /* auto notes: slow, overlapping, on the chosen track */
        if (autoplay && midi_is_open()) {
            auto_timer -= dt;
            if (auto_timer <= 0.f) {
                auto_timer = 3.f + (float)(rand() % 300) / 100.f;
                int note = BASE + SCALE[rand() % 6];
                play_note(track, note, 70 + rand() % 30, now, 4.f + (float)(rand() % 300) / 100.f);
            }
        }
        release_pending(now, 0);

        /* knob sweep: a slow 10-second rise and fall */
        if (sweep_on && midi_is_open()) {
            sweep_ph += dt / 10.f;
            if (sweep_ph >= 1.f) sweep_ph -= 1.f;
            int v = (int)(63.5f - 63.5f * cosf(sweep_ph * 6.2831853f));
            if (v != sweep_last) { midi_cc(track, CCS[sweep_cc], v); sweep_last = v; }
        }

        if (flash > 0.f) flash -= dt * 2.f;
        if (flash < 0.f) flash = 0.f;

        draw(now);
        SDL_UpdateTexture(tex, NULL, FB, W * 4);
        int w, h; SDL_GetRendererOutputSize(ren, &w, &h);
        SDL_Rect dst;
        if (w * 3 > h * 4) { dst.h = h; dst.w = h * 4 / 3; } else { dst.w = w; dst.h = w * 3 / 4; }
        dst.x = (w - dst.w) / 2; dst.y = (h - dst.h) / 2;
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, &dst);
        SDL_RenderPresent(ren);

        Uint32 spent = SDL_GetTicks() - nowms;
        if (spent < 33) SDL_Delay(33 - spent);
    }

    /* never leave notes hanging on the FM-1 */
    release_pending(0.f, 1);
    if (manual_note >= 0) midi_note_off(manual_ch, manual_note);
    midi_all_off();
    midi_close();

    free(FB);
    if (pad) SDL_GameControllerClose(pad);
    if (joy) SDL_JoystickClose(joy);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("bye\n");
    return 0;
}
