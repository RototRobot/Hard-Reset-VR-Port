#include "pad.h"
#include "camera.h"
#include "dev_command.h"
#include "gamepad.h"
#include "menu_buttons.h"
#include "script.h"
#include "settings_menu.h"
#include "vr_session.h"
#include "weapon_wheel.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hrvr
{
    namespace
    {
        // As in xinput.h, which would tie us to one version of the DLL.
        struct Pad
        {
            WORD buttons;
            BYTE left_trigger, right_trigger;
            SHORT lx, ly, rx, ry;
        };
        struct State { DWORD packet; Pad pad; };
        struct Rumble { WORD left, right; };
        enum : WORD { Up = 1, Down = 2, Left = 4, Right = 8, Start = 0x10,
                      Back = 0x20, LThumb = 0x40, RThumb = 0x80, LB = 0x100,
                      RB = 0x200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000 };

        typedef DWORD(WINAPI* GetFn)(DWORD, State*);
        typedef DWORD(WINAPI* SetFn)(DWORD, Rumble*);
        GetFn* const kGet = (GetFn*)0x00A4135C;
        SetFn* const kSet = (SetFn*)0x00A41358;
        GetFn g_get = nullptr;
        SetFn g_set = nullptr;
        DWORD g_packet = 0;
        Pad g_last{};

        // Set in menus: nothing held there may act once back in the game.
        volatile LONG g_wait_release = 0;

        // The gun in the hand as far as we know (0: we do not) and since when.
        // The mode it is still to be put in: the game takes that only once the
        // gun is up, 0.6 to 0.8 s after the change, so it is asked repeatedly.
        const DWORD kSwap = 600, kUp = 1300, kAgain = 100;     // ms
        int g_held = 0, g_mode = 0;
        DWORD g_took = 0, g_asked = 0;
        void took(int weapon)
        {
            g_held = weapon;
            g_took = GetTickCount();
        }

        // A button with two uses: 1 when let go after a tap, 2 once held.
        struct Dual
        {
            DWORD since = 0;
            bool down = false, used = false;
            int operator()(bool now_down)
            {
                const DWORD now = GetTickCount();
                int r = 0;
                if (now_down && !down)
                {
                    since = now;
                    used = false;
                }
                if (now_down && !used && now - since >= 500)
                {
                    used = true;
                    r = 2;
                }
                if (!now_down && down && !used)
                    r = 1;
                down = now_down;
                return r;
            }
            void drop() { used = true; }
        };

        // Sprint: a click of the walking stick starts it until the stick is
        // let go, clicked again or the charge is used up. Held in, it is held.
        bool sprint(bool click, float x, float y)
        {
            static bool on = false, down = false, was_on = false;
            static DWORD since = 0;
            const DWORD now = GetTickCount();
            const bool pushed = x * x + y * y > 0.09f;
            if (click && !down)
            {
                was_on = on;
                since = now;
            }
            if (click)
                on = pushed;
            else if (down && (was_on || now - since > 400))
                on = false;
            // A full charge lasts 1.5 s. Kept on, the game would go on in
            // short bursts as it comes back.
            if (!pushed || (!click && now - since > 2000))
                on = false;
            down = click;
            return on;
        }

        BYTE trigger(float v) { return (BYTE)(fminf(fmaxf(v, 0), 1) * 255); }
        SHORT axis(float v) { return (SHORT)(fminf(fmaxf(v, -1), 1) * 32767); }

        // A line as the game's key bindings have them. On the game's thread.
        void run_command(const char* line)
        {
            struct Text { void* type; BYTE* data; };
            struct Buffer { const char* text; int size, room; };
            const int size = (int)strlen(line) + 1;
            const Buffer buffer = { line, size, size };
            // The game's one copy of that text, made when there is none yet.
            const Text command = { (void*)0x00A8D078,
                ((BYTE*(__cdecl*)(const Buffer*))0x00765AA0)(&buffer) };
            if (!command.data)
                return;
            // The callee gives back a reference; counted under the game's lock.
            typedef void(__fastcall* Lock)(void*);
            void* const lock = *(void**)0x00ADEBE0;
            if (lock)
                ((*(Lock**)lock)[3])(lock);
            ++*(int*)(command.data + 4);
            if (lock)
                ((*(Lock**)lock)[4])(lock);
            ((void(__stdcall*)(Text))0x00955E80)(command);
        }

        void fill(const VrInput& in, Pad& p)
        {
            // Hands by what they do.
            const int gun = config().left_handed ? 0 : 1, off = 1 - gun;
            const int walk = vr_move_hand(), turn = 1 - walk;
            // A and B are over the turning stick, X and Y over the walking one.
            p.lx = axis(in.stick[walk][0]);
            p.ly = axis(in.stick[walk][1]);
            p.right_trigger = trigger(in.trigger[gun]);
            p.left_trigger = trigger(in.trigger[off]);
            WORD b = 0;
            if (in.primary[turn]) b |= A;
            // B, X and Y do not go to the game as they are: see get_state.
            if (in.secondary[turn]) b |= B;
            if (in.secondary[walk]) b |= Y;
            if (in.primary[walk] && !menu_buttons_missing()) b |= X;
            if (in.click[walk]) b |= LThumb;
            if (in.click[turn]) b |= RThumb;
            if (menu_pause_pressed()) b |= Start;
            if (in.menu[1] || in.trackpad[gun]) b |= Back;
            const float x = in.stick[turn][0], y = in.stick[turn][1];
            // Sideways turns the player and is not the pad's business.
            if (!wheel_has_stick() && fabsf(y) > 0.75f && fabsf(y) > fabsf(x) * 1.5f)
                b |= y > 0 ? Up : Down;
            // Not before the first level: Escape in the main menu quits.
            static bool played = false;
            played = played || camera_in_game();
            if (config().fake_buttons && played && GetTickCount() % 3000 < 200)
            {
                b |= (WORD)config().fake_buttons & ~X;
                if (config().fake_buttons & 0x10000)
                    p.right_trigger = 255;
                if (config().fake_buttons & 0x20000)
                    p.left_trigger = 255;
            }
            p.buttons = b;
        }

        // A gamepad with the gun: the game's own layout, but the right stick
        // turns the player as a controller's does (vr_turn_stick) and its
        // click is the mod's.
        void own_pad(Pad& p)
        {
            static bool was_game = false, was_open = false, wait = false;
            const bool game = camera_in_game(), open = menu_open();
            // What closed a menu does nothing more.
            if (was_open && !open)
                wait = true;
            was_open = open;
            if (game != was_game)
                g_held = g_mode = 0;
            was_game = game;
            if (wait && !p.buttons && p.left_trigger < 30 && p.right_trigger < 30)
                wait = false;
            if (open || wait)
            {
                p.buttons = 0;
                p.left_trigger = p.right_trigger = 0;
            }
            if (open)
                p = Pad{};
            if (!game)
                return;
            p.rx = p.ry = 0;
            const bool both = (p.buttons & LThumb) && (p.buttons & RThumb);
            if (sprint((p.buttons & LThumb) != 0 && !both, p.lx / 32767.0f, p.ly / 32767.0f))
                p.buttons |= LThumb;
            else
                p.buttons &= ~LThumb;
            p.buttons &= ~RThumb;
        }

        DWORD WINAPI get_state(DWORD user, State* s)
        {
            State real{};
            DWORD r = g_get(user, &real);
            if (user == 0)
            {
                dev_command_frame(&run_command);
                if (camera_in_game() && wheel_asks())
                {
                    int slot = 0;
                    const int owned = script_owned(&slot);
                    if (owned >= 0)
                        wheel_owned(owned);
                    // While guns change over ours is the newer knowledge.
                    if ((slot == 1 || slot == 2) && (!g_held || GetTickCount() - g_took > kUp))
                        g_held = slot;
                    wheel_drawn(g_held ? g_held : 1);
                }
            }
            const VrInput in = vr_input();
            // A PlayStation pad, which Windows' own list of pads has not got.
            if (user == 0 && r != ERROR_SUCCESS && (gamepad_on() || !in.active))
            {
                Gamepad direct;
                if (gamepad_direct(&direct))
                {
                    memcpy(&real.pad, &direct, sizeof(direct));
                    static Pad last{};
                    static DWORD packet = 0;
                    if (memcmp(&last, &real.pad, sizeof(last)) != 0)
                        ++packet;
                    last = real.pad;
                    real.packet = packet;
                    r = ERROR_SUCCESS;
                }
            }
            if (user == 0 && gamepad_on() && r == ERROR_SUCCESS)
            {
                if (s)
                {
                    own_pad(real.pad);
                    *s = real;
                }
                return r;
            }
            if (user != 0 || !in.active || !config().controls)
            {
                if (r == ERROR_SUCCESS && s)
                    *s = real;
                return r;
            }
            // Menus are pointed at like with a mouse. With a pad connected the
            // game would keep its own selection lit instead.
            if (!camera_in_game())
            {
                g_held = g_mode = 0;    // it may be another game afterwards
                if (r == ERROR_SUCCESS && s)
                    *s = real;
                return r;
            }
            if (!s)
                return ERROR_SUCCESS;
            Pad p{};
            if (!menu_open())
                fill(in, p);
            if (g_wait_release && !menu_open())
            {
                if (!p.buttons && p.left_trigger < 30 && p.right_trigger < 30)
                    g_wait_release = 0;
                p.buttons = 0;
                p.left_trigger = p.right_trigger = 0;
            }
            static bool b_down = false;
            const bool b = (p.buttons & B) != 0;
            p.buttons &= ~B;
            if (b && !b_down)
            {
                run_command("toggle_weapon");
                took(g_held ? 3 - g_held : 0);
            }
            b_down = b;
            // The walking hand's two buttons, a tap and a hold each.
            static Dual x_button, y_button;
            const int x = x_button((p.buttons & X) != 0);
            const int y = y_button((p.buttons & Y) != 0);
            if (menu_open())
            {
                x_button.drop();
                y_button.drop();
            }
            p.buttons &= ~(X | Y);
            const char* const line = x == 1 ? "arrow_toggle" : x == 2 ? "save" :
                y == 1 ? "menu_pda" : y == 2 ? "menu_objectives" : nullptr;
            if (line)
            {
                log("pad: %s", line);
                run_command(line);
            }
            if (sprint((p.buttons & LThumb) != 0, p.lx / 32767.0f, p.ly / 32767.0f))
                p.buttons |= LThumb;
            else
                p.buttons &= ~LThumb;
            int weapon, mode;
            if (wheel_take(&weapon, &mode))
            {
                char pick[32];
                sprintf_s(pick, "select_weapon %d", weapon);
                run_command(pick);
                if (weapon != g_held)
                    took(weapon);
                g_mode = mode;
                static unsigned n = 0;
                if (n++ < 30)
                    log("pad: weapon %d, mode %d", weapon, mode);
            }
            // The mode goes to the gun in the hand, which is the other one for
            // a moment yet. Up and down on the stick choose anew.
            if (p.buttons & (Up | Down))
                g_mode = 0;
            const DWORD now = GetTickCount();
            if (g_mode && now - g_took >= kSwap && now - g_asked >= kAgain)
            {
                // One not bought yet: the game leaves it as it is.
                char pick[32];
                sprintf_s(pick, "weapon_mode %d", g_mode);
                run_command(pick);
                g_asked = now;
                if (now - g_took >= kUp)
                    g_mode = 0;
            }
            if (r == ERROR_SUCCESS && !menu_open())
            {
                p.buttons |= real.pad.buttons;
                if (real.pad.left_trigger > p.left_trigger)
                    p.left_trigger = real.pad.left_trigger;
                if (real.pad.right_trigger > p.right_trigger)
                    p.right_trigger = real.pad.right_trigger;
                if (abs(real.pad.lx) > abs(p.lx)) p.lx = real.pad.lx;
                if (abs(real.pad.ly) > abs(p.ly)) p.ly = real.pad.ly;
            }
            static bool said = false;
            if (!said)
            {
                said = true;
                log("pad: the controllers are the game's pad");
            }
            if (memcmp(&p, &g_last, sizeof(p)) != 0)
            {
                g_last = p;
                ++g_packet;
            }
            s->packet = g_packet;
            s->pad = p;
            return ERROR_SUCCESS;
        }

        DWORD WINAPI set_state(DWORD user, Rumble* v)
        {
            if (user == 0 && v)
            {
                const float k = config().rumble;
                vr_rumble(gamepad_on() ? 0.0f : (v->left > v->right ? v->left : v->right) / 65535.0f);
                gamepad_rumble(gamepad_on() ? WORD(v->left * k) : 0,
                               gamepad_on() ? WORD(v->right * k) : 0);
            }
            const DWORD r = g_set(user, v);
            return user == 0 && (vr_input().active || gamepad_on()) ? ERROR_SUCCESS : r;
        }
    }

    void pad_frame()
    {
        const BYTE* const connected = (const BYTE*)0x00DCD5BC;
        const HWND wnd = *(const HWND*)0x00BAF8B4;
        static DWORD last = 0;
        static bool was_game = false, armed = false, down = false;
        const VrInput in = vr_input();
        const DWORD t = GetTickCount();
        static DWORD told = 0;
        if (wnd && !*connected && gamepad_connected() && (gamepad_on() || !in.active) &&
            t - told >= 1000)
        {
            told = t;
            PostMessageW(wnd, 0x0219, 7, 0);    // as below
        }
        if (!g_get || !wnd || gamepad_on() || !in.active || !config().controls)
            return;
        const bool game = camera_in_game();
        if (game != was_game)
        {
            was_game = game;
            last = 0;
            armed = false;
            if (!game)
            {
                g_wait_release = 1;
                vr_rumble(0);
            }
        }
        // Back and menu are the Escape key there; not the press that opened it.
        Pad p{};
        fill(in, p);
        const bool back = !game && (p.buttons & (B | Start | Back)) != 0;
        if (menu_open())
            armed = false;
        else if (!back)
            armed = true;
        const bool press = back && armed;
        if (press != down)
        {
            down = press;
            PostMessageW(wnd, press ? WM_KEYDOWN : WM_KEYUP, VK_ESCAPE,
                         press ? 0x00010001 : (LPARAM)0xC0010001);
        }
        const DWORD now = GetTickCount();
        if (game && !*connected && (!last || now - last >= 1000))
        {
            last = now;
            // WM_DEVICECHANGE, DBT_DEVNODES_CHANGED
            PostMessageW(wnd, 0x0219, 7, 0);
        }
    }

    void pad_hold()
    {
        g_wait_release = 1;
        vr_rumble(0);
    }

    bool pad_install()
    {
        DWORD old = 0;
        if (!VirtualProtect((void*)kSet, 8, PAGE_READWRITE, &old))
            return false;
        g_set = *kSet;
        g_get = *kGet;
        *kSet = &set_state;
        *kGet = &get_state;
        VirtualProtect((void*)kSet, 8, old, &old);
        gamepad_start((GamepadGet)g_get);
        log("pad: hooked");
        return true;
    }
}
