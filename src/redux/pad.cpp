// The VR controllers as the Xbox pad the game already knows. In play the
// buttons lie as in the mod for the first Hard Reset, and what the pad has no
// button for is run as a key binding. A real pad still works beside them.

#include "redux.h"
#include "../vr/menu_buttons.h"
#include "../vr/vr_backend.h"
#include "../vr/xr_runtime.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdlib>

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
        enum : WORD { Up = 1, Down = 2, Left = 4, Right = 8, Start = 0x10, Back = 0x20, LThumb = 0x40, RThumb = 0x80,
                      LB = 0x100, RB = 0x200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000 };

        SRWLOCK g_lock = SRWLOCK_INIT;
        Pad g_pad{};                    // the controllers, as a pad's buttons
        float g_turn = 0;
        volatile LONG g_rumble = 0;     // of 65535

        BYTE trigger(float v) { return (BYTE)(fminf(fmaxf(v, 0), 1) * 255); }
        SHORT axis(float v) { return (SHORT)(fminf(fmaxf(v, -1), 1) * 32767); }

        // A line as the game's key bindings have them. On the game's thread.
        void run_command(const char* line)
        {
            void* text[2]{};
            ((void* (*)(void*, const char*))0x14004E534)(text, line);
            ((void (*)(void*, void*, int))0x1400C3B40)((void*)0x140D45CC8, text, 1);
            static unsigned n = 0;
            if (n++ < 60)
                log("pad: %s", line);
        }

        // A button with two uses: 1 when let go after a tap, 2 once held.
        struct Dual
        {
            ULONGLONG since = 0;
            bool down = false, used = false;
            int operator()(bool now_down, unsigned ms)
            {
                const ULONGLONG now = GetTickCount64();
                int r = 0;
                if (now_down && !down)
                {
                    since = now;
                    used = false;
                }
                if (now_down && !used && now - since >= ms)
                {
                    used = true;
                    r = 2;
                }
                if (!now_down && down && !used)
                    r = 1;
                down = now_down;
                return r;
            }
        };

        // Sprint: a click of the walking stick starts it until the stick is
        // let go or clicked again. Held in, it is held.
        bool sprint(bool click, float x, float y)
        {
            static bool on = false, down = false, was_on = false;
            static ULONGLONG since = 0;
            const ULONGLONG now = GetTickCount64();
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
            if (!pushed || (!click && now - since > 2000))
                on = false;
            down = click;
            return on;
        }

        // From the controllers' buttons to what they do in play. `p` has them
        // as a pad's: A and B at the gun hand, X and Y at the other, LB the
        // other hand's grip, RB the gun hand's.
        void play(Pad& p)
        {
            const WORD in = p.buttons;
            WORD out = in & (A | Start);    // jump and use, pause
            // The game keeps this in its own settings, so off has to be said too.
            static bool said = false;
            if (!said)
                run_command(config().katana_always ? "d_force_enable_katana 1"
                                                   : "d_force_enable_katana 0");
            said = true;

            // The game's own wheel has all the weapons, with the katana in the
            // middle: either grip held brings it up, a tap takes a weapon.
            static Dual grip[2], b_button, x_button, y_button;
            static bool wheel = false, stick_busy = false;
            const int first = grip[0]((in & LB) != 0, 200);
            const int second = grip[1]((in & RB) != 0, 200);
            if (first == 2 || second == 2)
                wheel = true;
            else if (!grip[0].down && !grip[1].down)
                wheel = false;
            if (wheel)
                out |= LB;
            else if (first == 1)
                run_command("select_weapon 1");
            else if (second == 1)
                run_command("select_weapon 2");

            const int b = b_button((in & B) != 0, 300);
            if (b)
                run_command(b == 1 ? "toggle_weapon" : "select_weapon 3");
            const int x = x_button((in & X) != 0, 500);
            if (x && menu_buttons_missing())
                out |= Start;
            else if (x)
                run_command(x == 1 ? "arrow_toggle" : "quicksave");
            const int y = y_button((in & Y) != 0, 500);
            if (y)
                run_command(y == 1 ? "menu_pda" : "menu_objectives");
            static WORD before = 0;
            if (in & ~before & Back)
                run_command("menu_objectives");
            if (in & ~before & RThumb)
                run_command("flashlight_toggle");
            before = in;
            if (sprint((in & LThumb) != 0, p.lx / 32767.0f, p.ly / 32767.0f))
                out |= RB;

            // The turning stick: the wheel's while that is up, and until it is
            // back in the middle. Sideways turns the player (hands.cpp), up and
            // down change the weapon's mode.
            const int ax = abs(p.rx), ay = abs(p.ry);
            if (wheel)
                stick_busy = true;
            else if (ax < 9000 && ay < 9000)
                stick_busy = false;
            if (!stick_busy && ay > 24500 && ay > ax * 3 / 2)
                out |= p.ry > 0 ? Right : Left;
            if (hands_on())
            {
                g_turn = stick_busy ? 0 : p.rx / 32767.0f;
                if (!wheel)
                    p.rx = p.ry = 0;
            }
            else
                g_turn = 0;

            // A swing of the arm is an attack, and so is the trigger.
            if (hands_sword())
            {
                if (p.right_trigger > 60 || p.left_trigger > 60)
                    hands_attack();
                else if (hands_swing())
                    p.right_trigger = 255;
            }
            p.buttons = out;
        }

        void further(SHORT& to, SHORT other) { if (abs(other) > abs(to)) to = other; }
    }

    void pad_frame()
    {
        Pad p{};
        const bool active = xr_input_active() && config().controls;
        if (active)
        {
            // Hands by what they do: the gun hand turns and fires.
            const int gun = config().left_handed ? 0 : 1, off = 1 - gun;
            const int walk = config().swap_sticks ? gun : off, turn = 1 - walk;
            float x = 0, y = 0;
            xr_input_stick(walk, &x, &y);
            p.lx = axis(x);
            p.ly = axis(y);
            xr_input_stick(turn, &x, &y);
            p.rx = axis(x);
            p.ry = axis(y);
            p.right_trigger = trigger(xr_input_trigger(gun));
            p.left_trigger = trigger(xr_input_trigger(off));
            static bool grip[2]{};
            for (int h = 0; h < 2; ++h)
                grip[h] = xr_input_squeeze(h) > (grip[h] ? 0.4f : 0.6f);
            const bool stick[2] = { xr_input_button(0, XrButtonStick), xr_input_button(1, XrButtonStick) };
            WORD b = 0;
            if (xr_input_button(gun, XrButtonPrimary)) b |= A;
            if (xr_input_button(gun, XrButtonSecondary)) b |= B;
            if (xr_input_button(off, XrButtonPrimary)) b |= X;
            if (xr_input_button(off, XrButtonSecondary)) b |= Y;
            if (grip[off]) b |= LB;
            if (grip[gun]) b |= RB;
            bool menu[2] = { xr_input_button(0, XrButtonMenu), xr_input_button(1, XrButtonMenu) };
            menu_buttons_frame(oxr_menu_lost(), menu);
            // Both sticks clicked are Start too, for a controller whose menu
            // button does not arrive at all.
            if (menu[0] || (stick[0] && stick[1])) b |= Start;
            else
            {
                if (stick[walk]) b |= LThumb;
                if (stick[turn]) b |= RThumb;
            }
            if (menu[1]) b |= Back;
            // The walking stick held in without being pushed: where the player
            // looks becomes the middle, in menus too.
            static ULONGLONG held = 0;
            const ULONGLONG now = GetTickCount64();
            if (!stick[walk] || stick[turn] || abs(p.lx) > 9000 || abs(p.ly) > 9000)
                held = 0;
            else if (!held)
                held = now;
            else if (held != ~0ull && now - held > 700)
            {
                held = ~0ull;
                session_recentre();
                xr_input_haptic(walk, 0.08f, 0, 0.6f);
                log("pad: recentred");
            }
            p.buttons = b;
            static bool said = false;
            if (!said)
                log("pad: the controllers are the game's pad");
            said = true;
            const float shake = g_rumble / 65535.0f;
            if (shake > 0.02f)
                for (int h = 0; h < 2; ++h)
                    xr_input_haptic(h, 0.03f, 0, shake);
        }
        AcquireSRWLockExclusive(&g_lock);
        g_pad = p;
        ReleaseSRWLockExclusive(&g_lock);
    }

    // Controllers asleep are a pad nobody touches: a pad that is gone makes
    // the game pause.
    unsigned long pad_state(void* out, unsigned long real)
    {
        if (!out || !config().vr_enabled || !config().controls || session_failed())
            return real;
        State& s = *(State*)out;
        if (real != ERROR_SUCCESS)
            s = State{};
        AcquireSRWLockShared(&g_lock);
        Pad p = g_pad;
        ReleaseSRWLockShared(&g_lock);

        // What is held when a menu closes must not act in the game, nor what
        // closed it.
        static bool was_play = false, wait = false;
        const bool now_play = camera_playing();
        if (now_play != was_play)
            wait = true;
        was_play = now_play;
        if (wait)
        {
            if (!p.buttons && p.left_trigger < 30 && p.right_trigger < 30)
                wait = false;
            p.buttons = 0;
            p.left_trigger = p.right_trigger = 0;
        }
        if (now_play)
            play(p);
        else
            g_turn = 0;
        s.pad.buttons |= p.buttons;
        if (p.left_trigger > s.pad.left_trigger) s.pad.left_trigger = p.left_trigger;
        if (p.right_trigger > s.pad.right_trigger) s.pad.right_trigger = p.right_trigger;
        further(s.pad.lx, p.lx);
        further(s.pad.ly, p.ly);
        further(s.pad.rx, p.rx);
        further(s.pad.ry, p.ry);
        static DWORD packet = 0;
        s.packet = ++packet;
        return ERROR_SUCCESS;
    }

    float pad_turn() { return g_turn; }

    void pad_rumble(const void* vibration)
    {
        const WORD* const v = (const WORD*)vibration;
        if (v)
            g_rumble = v[0] > v[1] ? v[0] : v[1];
    }
}
