// The VR controllers as the Xbox pad the game already knows. In play the
// buttons lie as in the mod for the first Hard Reset, and what the pad has no
// button for is run as a key binding. A real pad still works beside them.

#include "redux.h"
#include "../vr/aim_target.h"
#include "../vr/gamepad.h"
#include "../vr/menu_buttons.h"
#include "../vr/two_hands.h"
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
        Buttons g_buttons{};            // and as they are
        float g_turn = 0;
        volatile LONG g_rumble = 0;     // of 65535

        BYTE trigger(float v) { return (BYTE)(fminf(fmaxf(v, 0), 1) * 255); }
        SHORT axis(float v) { return (SHORT)(fminf(fmaxf(v, -1), 1) * 32767); }

        // A line as the game's key bindings have them. On the game's thread.
        void run_command(const char* line)
        {
            void* text[2]{};
            ((void* (*)(void*, const char*))game(0x14004E534))(text, line);
            ((void (*)(void*, void*, int))game(0x1400C3B40))((void*)game(0x140D45CC8), text, 1);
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

        // Dash: one for each click of the walking stick, however long that is
        // held in. The game dashes on the button's press, where the stick is
        // pushed; a click may come a moment before the push.
        bool dash(bool click, float x, float y)
        {
            static bool down = false, ready = false;
            static ULONGLONG since = 0, until = 0;
            const ULONGLONG now = GetTickCount64();
            if (click && !down)
            {
                ready = true;
                since = now;
            }
            down = click;
            if (ready && now - since > 250)
                ready = false;
            if (ready && x * x + y * y > 0.09f)
            {
                ready = false;
                until = now + 100;
            }
            return now < until;
        }

        // From the controllers' buttons to what they do in play. `p` has them
        // as a pad's: A and B over the turning stick, X and Y the walking one, LB the
        // other hand's grip, RB the gun hand's.
        void play(Pad& p)
        {
            const WORD in = p.buttons;
            WORD out = in & (A | Start);    // jump and use, pause
            // The game keeps this in its own settings, so off has to be said too.
            static int katana = -1;
            if (katana != int(config().katana_always))
                run_command(config().katana_always ? "d_force_enable_katana 1"
                                                   : "d_force_enable_katana 0");
            katana = config().katana_always;

            // The game's own wheel has all the weapons, with the katana in the
            // middle: either grip held brings it up, a tap takes a weapon. Or
            // the gun hand's alone, and only the wheel.
            static Dual grip[2], b_button, x_button, y_button;
            static bool wheel = false, stick_busy = false;
            const bool one = config().wheel_gun_hand;
            const int first = grip[0]((in & LB) != 0 && !one, 200);
            const int second = grip[1]((in & RB) != 0, 200);
            if (first == 2 || second == 2)
                wheel = true;
            else if (!grip[0].down && !grip[1].down)
                wheel = false;
            if (wheel)
                out |= LB;
            else if (first == 1)
                run_command("select_weapon 1");
            else if (second == 1 && !one)
                run_command("select_weapon 2");

            const int b = b_button((in & B) != 0, 300);
            if (b)
                run_command(b == 1 ? "toggle_weapon" : "select_weapon 3");
            const int x = x_button((in & X) != 0, 500);
            if (x)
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
            if (dash((in & LThumb) != 0, p.lx / 32767.0f, p.ly / 32767.0f))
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
                else if (hands_swing() && !gamepad_on())
                    p.right_trigger = 255;
            }
            p.buttons = out;
        }

        void further(SHORT& to, SHORT other) { if (abs(other) > abs(to)) to = other; }
    }

    namespace
    {
        const unsigned kHold = 600, kHoldStick = 900, kPulse = 150;     // ms

        Buttons read_buttons()
        {
            Buttons b{};
            b.active = xr_input_active() && config().controls;
            for (int h = 0; b.active && h < 2; ++h)
            {
                b.primary[h] = xr_input_button(h, XrButtonPrimary);
                b.secondary[h] = xr_input_button(h, XrButtonSecondary);
                b.click[h] = xr_input_button(h, XrButtonStick);
                b.menu[h] = xr_input_button(h, XrButtonMenu);
                b.trigger[h] = xr_input_trigger(h);
                b.squeeze[h] = xr_input_squeeze(h);
                xr_input_stick(h, &b.stick[h][0], &b.stick[h][1]);
            }
            if (b.active)
                menu_buttons_frame(oxr_menu_lost(), b.menu);
            return b;
        }

        // The buttons with a second use when held: the menu button and both
        // sticks together, a tap to pause and held for the mod's own menu;
        // each stick alone, held in to recentre. What a tap then does begins
        // when it is let go. Returns the pad's buttons for it.
        WORD held_buttons(const Buttons& in, int off, int turn)
        {
            const ULONGLONG now = GetTickCount64();
            static ULONGLONG start_until = 0, light_until = 0;
            static Dual menu, sticks;
            // The off hand's lower button closes the menu; X stands in for a
            // menu button that does not reach us.
            const int m = menu(in.menu[0] || (settings_open() ? in.primary[off] :
                               in.primary[1 - turn] && menu_buttons_missing()), kHold);
            const int s = sticks(in.click[0] && in.click[1], kHoldStick);
            if (m == 2 || s == 2)
                settings_open(!settings_open());
            else if (m == 1 && target_on())
                target_stop(false);
            else if (m == 1 && settings_open())
                settings_open(false);
            else if (m == 1 || s == 1)
                start_until = now + kPulse;

            // One stick. Once both were in, neither counts until both are out.
            static bool both = false;
            both = (both && (in.click[0] || in.click[1])) || (in.click[0] && in.click[1]);
            static ULONGLONG since[2]{};
            static bool down[2]{}, used[2]{}, paired[2]{};
            for (int h = 0; h < 2; ++h)
            {
                const float* const at = in.stick[h];
                if (in.click[h] && !down[h])
                {
                    since[h] = now;
                    used[h] = paired[h] = false;
                }
                paired[h] = paired[h] || both;
                // Pushed as well, it is the dash.
                if (both || at[0] * at[0] + at[1] * at[1] > 0.16f)
                    used[h] = true;
                if (in.click[h] && !used[h] && now - since[h] >= kHoldStick)
                {
                    used[h] = true;
                    session_recentre();
                    xr_input_haptic(h, 0.08f, 0, 0.6f);
                    log("pad: recentred");
                }
                if (!in.click[h] && down[h] && !paired[h] && h == turn && now - since[h] < 500)
                    light_until = now + kPulse;
                down[h] = in.click[h];
            }

            static bool insert = false;
            DWORD process = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &process);
            const bool key = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0 &&
                             process == GetCurrentProcessId();
            if (key && !insert)
                settings_open(!settings_open());
            insert = key;

            WORD b = 0;
            if (now < start_until) b |= Start;
            if (now < light_until) b |= RThumb;
            if (in.click[1 - turn] && !both) b |= LThumb;
            return b;
        }
    }

    void pad_read()
    {
        const Buttons in = read_buttons();
        AcquireSRWLockExclusive(&g_lock);
        g_buttons = in;
        ReleaseSRWLockExclusive(&g_lock);
    }

    void pad_frame()
    {
        Pad p{};
        const Buttons in = pad_buttons();
        // Hands by what they do. A and B are over the turning stick, X and Y
        // over the walking one, whatever hand has the gun.
        const int gun = config().left_handed ? 0 : 1, off = 1 - gun;
        const int walk = config().swap_sticks ? 1 : 0, turn = 1 - walk;
        WORD b = held_buttons(in, off, turn);
        if (in.active)
        {
            p.lx = axis(in.stick[walk][0]);
            p.ly = axis(in.stick[walk][1]);
            p.rx = axis(in.stick[turn][0]);
            p.ry = axis(in.stick[turn][1]);
            p.right_trigger = trigger(in.trigger[gun]);
            p.left_trigger = trigger(in.trigger[off]);
            // What clicks in a menu is not the pad's too, nor the game's when
            // that click has closed the menu.
            static bool clicks = false;
            const bool press = in.trigger[gun] > 0.12f || in.primary[gun];
            clicks = press && (clicks || pointer_active());
            if (clicks)
                p.right_trigger = 0;
            static bool grip[2]{};
            for (int h = 0; h < 2; ++h)
                grip[h] = in.squeeze[h] > (grip[h] ? 0.4f : 0.6f);
            if (in.primary[turn] && !(clicks && turn == gun)) b |= A;
            if (in.secondary[turn]) b |= B;
            if (in.primary[walk] && !menu_buttons_missing() && !(clicks && walk == gun)) b |= X;
            if (in.secondary[walk]) b |= Y;
            // On the gun it holds that, and nothing else.
            if (grip[off] && !two_hands_grip()) b |= LB;
            if (grip[gun]) b |= RB;
            if (in.menu[1]) b |= Back;
            static bool back = false;
            if (in.secondary[gun] && !back && !target_on())
                settings_open(false);
            back = in.secondary[gun];
            static bool said = false;
            if (!said)
                log("pad: the controllers are the game's pad");
            said = true;
            const float shake = g_rumble / 65535.0f * config().rumble;
            if (shake > 0.02f)
                for (int h = 0; h < 2; ++h)
                    xr_input_haptic(h, 0.03f, 0, shake);
        }
        p.buttons = b;
        AcquireSRWLockExclusive(&g_lock);
        g_pad = p;
        ReleaseSRWLockExclusive(&g_lock);
    }

    Buttons pad_buttons()
    {
        AcquireSRWLockShared(&g_lock);
        const Buttons b = g_buttons;
        ReleaseSRWLockShared(&g_lock);
        return b;
    }

    namespace
    {
        // A gamepad with the gun: the game's own layout. The right stick
        // turns the player as a controller's does, unless the weapon wheel
        // has it, and its click is the mod's.
        void own_pad(Pad& p, bool playing)
        {
            static bool wheel = false;
            g_turn = 0;
            if (!playing)
                return;
            if (hands_on())
            {
                if (p.buttons & LB)
                    wheel = true;
                else if (abs(p.rx) < 9000 && abs(p.ry) < 9000)
                    wheel = false;
                if (!wheel)
                    g_turn = p.rx / 32767.0f;
                if (!(p.buttons & LB))
                    p.rx = p.ry = 0;
            }
            if (hands_sword() && (p.right_trigger > 60 || p.left_trigger > 60))
                hands_attack();
            p.buttons &= ~RThumb;
        }
    }

    // Controllers asleep are a pad nobody touches: a pad that is gone makes
    // the game pause.
    unsigned long pad_state(void* out, unsigned long real)
    {
        pointer_focus(real == ERROR_SUCCESS);
        if (!out || !config().vr_enabled || !config().controls || session_failed())
            return real;
        pointer_focus(true);
        State& s = *(State*)out;
        if (real != ERROR_SUCCESS)
        {
            // Perhaps a PlayStation pad, which XInput does not know.
            Gamepad direct;
            s = State{};
            if (gamepad_direct(&direct) && (gamepad_on() || !pad_buttons().active))
                memcpy(&s.pad, &direct, sizeof(direct));
        }
        AcquireSRWLockShared(&g_lock);
        Pad p = g_pad;
        ReleaseSRWLockShared(&g_lock);

        // What is held when a menu closes must not act in the game, nor what
        // closed it. The mod's own menu keeps everything to itself.
        static bool was_play = false, was_open = false, wait = false;
        const bool now_play = camera_playing(), open = settings_open();
        if (now_play != was_play || open != was_open)
            wait = true;
        was_play = now_play;
        was_open = open;
        const bool own = gamepad_on();
        if (own)
            p = s.pad;
        if (wait)
        {
            if (!p.buttons && p.left_trigger < 30 && p.right_trigger < 30)
                wait = false;
            p.buttons = 0;
            p.left_trigger = p.right_trigger = 0;
        }
        if (open)
            p = Pad{};
        if (own)
        {
            own_pad(p, now_play);
            s.pad = Pad{};
        }
        else if (now_play)
            play(p);
        else
            g_turn = 0;
        if (open)
            p = Pad{};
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
        {
            const float k = config().rumble;
            const bool own = gamepad_on();
            g_rumble = own ? 0 : v[0] > v[1] ? v[0] : v[1];
            gamepad_rumble(own ? WORD(v[0] * k) : 0, own ? WORD(v[1] * k) : 0);
        }
    }
}
