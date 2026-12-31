#include "arms.h"
#include "arm_reach.h"
#include "camera.h"
#include "hands.h"
#include "moves.h"
#include "two_hands.h"
#include "shaders/arms_vs.h"
#include "shaders/arms_normals_ps.h"
#include "shaders/arms_colours_ps.h"

#include "../body_tool/shared.h"
#include "../common/config.h"
#include "../common/log.h"

#include <cstdio>
#include <string>
#include <vector>

namespace hrvr
{
    namespace
    {
        const int kMost = 73;               // bones the shader has room for
        // The model from Redux, and the one that comes with the mod.
        // `eyes`: ahead and up, in the model at rest.
        struct Model { const wchar_t *folder, *skin, *head; float eyes[2]; };
        const Model kModels[2] = {
            { L"HardResetVR\\body\\", L"fletcher_01_a_", L"fletcher_head_01_a_", { 0.086f, 1.76f } },
            { L"HardResetVR\\body_free\\", L"skin_", nullptr, { 0.095f, 1.68f } } };
        const wchar_t kMoves[] = L"HardResetVR\\moves.bin";
        const char kMesh[] = "mesh_body";   // the parts with the body's skin
        enum { NoBody, Hands, Arms, Whole };    // [vr] body
        enum Part : unsigned char { Other, Upright, Arm, Fingers, Thumb, Index, Cuff };

        // How far the fingers on the handle point down from the barrel, degrees.
        const float kHandleDown = 15.0f;
        // The other hand under it: where across, from where to where along, how
        // low; and how far its fingers point to the gun's far side (degrees).
        const float kUnder[4] = { 0.18f, 0.45f, 0.70f, -0.36f }, kUnderTurn = 50;
        const float kCup = 0.6f;
        // How far each finger's joints close, degrees: all the way, on a
        // trigger, and the thumb.
        const float kClose[3] = { 55, 80, 45 }, kTrigger[3] = { 25, 45, 25 },
                    kThumb[3] = { 10, 25, 30 };

        // Hands alone end this far behind the hand's joint.
        const float kWrist = 0.02f;
        // How much of the head's nod takes the eyes forward, and down.
        const float kNodAhead = 0.65f, kNodDown = 0.35f;

        struct Vertex
        {
            float at[3], normal[3], tangent[4], uv[2];
            unsigned char weight[4], bone[4];
        };

        // --- the files ---
        bool g_tried = false;
        bool g_there[2]{};                      // which models' files are there
        int g_model = -1;                       // the one that is loaded
        std::vector<Vertex> g_vertices;
        std::vector<unsigned short> g_indices;  // all lists, one after the other
        enum List { OfHands, OfArms, OfBody, OfHead, kLists };
        unsigned g_first[kLists + 1];           // where each begins
        int g_bones = 0;
        int g_up[kMost], g_joint[2][kJoints], g_head_bone, g_neck_bone;
        Part g_part[kMost];
        signed char g_side[kMost];
        unsigned char g_finger[kMost];          // joint of a finger, 0..2
        enum { Hip, Knee, Foot, kLegJoints };
        int g_leg[2][kLegJoints];
        signed char g_on_leg[kMost];            // side * 3 + joint it hangs on, or -1
        bool g_on_head[kMost];
        Mat g_rest[kMost];      // to the parent
        Mat g_from[kMost];      // to the model
        float g_size = 1;       // of these two
        Mat g_bind[kMost];

        // --- the frame ---
        Mat g_pose[kMost];      // to the model
        Mat g_to[kMost];        // to the world
        float g_shown[kMost * 12];
        bool g_ready = false;
        int g_drawn = NoBody;       // how much of it
        bool g_heads = false;       // the head too
        float g_facing = 0, g_last_heading = 0, g_last_at[2];
        bool g_was = false;
        bool g_turning = false;

        // --- the device's ---
        IDirect3DVertexBuffer9* g_vb = nullptr;
        IDirect3DIndexBuffer9* g_ib = nullptr;
        IDirect3DVertexDeclaration9* g_layout = nullptr;
        IDirect3DVertexShader9* g_place = nullptr;
        IDirect3DPixelShader9 *g_normals = nullptr, *g_colours = nullptr;
        IDirect3DTexture9* g_picture[2][4]{};   // skin, bumps, shine, glow; the head's
        IDirect3DStateBlock9* g_state = nullptr;
        bool g_device_failed = false;

        std::wstring path(const wchar_t* name)
        {
            return std::wstring(exe_dir()) + kModels[g_model].folder + name;
        }

        std::vector<char> read(const std::wstring& name)
        {
            std::vector<char> all;
            FILE* f = nullptr;
            if (_wfopen_s(&f, name.c_str(), L"rb") || !f)
                return all;
            fseek(f, 0, SEEK_END);
            const long size = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (size > 0 && size < 64 << 20)
            {
                all.resize(size);
                if (fread(all.data(), 1, size, f) != size_t(size))
                    all.clear();
            }
            fclose(f);
            return all;
        }

        float half(unsigned short h)
        {
            const int e = h >> 10 & 31;
            const float m = float(h & 1023) / 1024;
            const float v = e ? ldexpf(1 + m, e - 15) : ldexpf(m, -14);
            return h & 0x8000 ? -v : v;
        }

        // Ten bits each, 0..1 for -1..1.
        void unpack(unsigned v, float* out)
        {
            for (int j = 0; j < 3; ++j)
                out[j] = float(v >> (10 * j) & 1023) / 1023 * 2 - 1;
            unit(out);
        }

        void from_turn(const float* q, const float* move, Mat m)
        {
            const float x = q[0], y = q[1], z = q[2], w = q[3];
            const Mat r = {
                { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0 },
                { 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0 },
                { 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0 },
                { move[0], move[1], move[2], 1 } };
            memcpy(m, r, sizeof(r));
        }

        bool learn(const hrvr_body::Bone* bones)
        {
            const auto find = [&](const char* name) {
                for (int i = 0; i < g_bones; ++i)
                    if (!strncmp(bones[i].name, name, sizeof(bones[i].name)))
                        return i;
                return -1;
            };
            bool ok = true;
            for (int s = 0; s < 2; ++s)
                for (int j = 0; j < kJoints; ++j)
                {
                    g_joint[s][j] = find((std::string(s ? "Right" : "Left") +
                                          kJointNames[j]).c_str());
                    ok = ok && g_joint[s][j] >= 0;
                }
            g_head_bone = find("Head");
            g_neck_bone = find("Neck");
            ok = ok && g_head_bone >= 0 && g_neck_bone >= 0;
            for (int s = 0; s < 2; ++s)
                for (int j = 0; j < kLegJoints; ++j)
                {
                    static const char* const names[] = { "UpLeg", "Leg", "Foot" };
                    g_leg[s][j] = find((std::string(s ? "Right" : "Left") + names[j]).c_str());
                    ok = ok && g_leg[s][j] >= 0;
                }
            static char all_names[kMost][33];
            memset(all_names, 0, sizeof(all_names));
            g_size = 1;
            for (int i = 0; ok && i < g_bones; ++i)
            {
                char (&n)[33] = all_names[i];
                memcpy(n, bones[i].name, 32);
                const int up = g_up[i] = bones[i].parent;
                ok = up < i;
                from_turn(bones[i].turn, bones[i].move, g_rest[i]);
                memcpy(g_bind[i], bones[i].bind, sizeof(Mat));
                if (up >= 0)
                    mul(g_rest[i], g_from[up], g_from[i]);
                else
                    memcpy(g_from[i], g_rest[i], sizeof(Mat));
                const bool left = !strncmp(n, "Left", 4), right = !strncmp(n, "Right", 5);
                g_side[i] = left ? 0 : right ? 1 : -1;
                g_part[i] = !strncmp(n, "Spine", 5) || i == g_neck_bone || i == g_head_bone
                                ? Upright : Other;
                g_finger[i] = 0;
                g_on_head[i] = i == g_head_bone || (up >= 0 && g_on_head[up]);
                g_on_leg[i] = up >= 0 ? g_on_leg[up] : -1;
                for (int s = 0; s < 2; ++s)
                    for (int j = 0; j < kLegJoints; ++j)
                        if (g_leg[s][j] == i)
                            g_on_leg[i] = (signed char)(s * kLegJoints + j);
                if (!left && !right)
                    continue;
                const int* const b = g_joint[right];
                for (int j = 0; j < kJoints; ++j)
                    if (b[j] == i)
                        g_part[i] = j == Shoulder ? Upright : j == HandRoll ? Cuff : Arm;
                if (up < 0 || g_part[i] != Other)
                    continue;
                const bool finger = g_part[up] >= Fingers && g_part[up] <= Index;
                if (up == b[Hand] || finger)
                {
                    g_part[i] = strstr(n, "Thumb") ? Thumb : strstr(n, "Index") ? Index : Fingers;
                    g_finger[i] = finger ? (unsigned char)(min(g_finger[up] + 1, 2)) : 0;
                }
            }
            // At rest it looks backwards, its left side on our right: the game's
            // animations turn it round.
            if (ok && g_from[g_joint[0][UpperArm]][3][0] > g_from[g_joint[1][UpperArm]][3][0])
                for (int i = 0; i < g_bones; ++i)
                    for (int r = 0; r < 4; ++r)
                        for (int j = 0; j < 2; ++j)
                            g_from[i][r][j] = -g_from[i][r][j];
            if (ok)
                moves_fit(all_names, g_up, g_from, g_bones);
            return ok;
        }

        // In first person the body is as large as the player, whatever the
        // world's scale: it has that scale too.
        void resize(float size)
        {
            for (int i = 0; i < g_bones && size != g_size; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    g_rest[i][3][j] *= size / g_size;
                    g_from[i][3][j] *= size / g_size;
                }
            g_size = size;
        }

        bool hand_bone(int i)
        {
            return g_side[i] >= 0 && (g_part[i] >= Fingers || i == g_joint[g_side[i]][Hand]);
        }

        bool load()
        {
            using namespace hrvr_body;
            const std::vector<char> file = read(path(L"body.bin"));
            Header h{};
            if (file.size() < sizeof(h))
                return false;
            memcpy(&h, file.data(), sizeof(h));
            const unsigned most = 1 << 20;
            if (h.magic != kMagic || h.version != kVersion || h.chunks > most ||
                h.bones > unsigned(kMost) || h.vertices > 65535 || h.indices > most ||
                file.size() != sizeof(h) + h.chunks * sizeof(Chunk) + h.bones * sizeof(Bone) +
                                   h.vertices * kVertexSize + h.indices * 2)
            {
                log("arms: body.bin is not one this version can use");
                return false;
            }
            const Chunk* const chunks = (const Chunk*)(file.data() + sizeof(h));
            const Bone* const bones = (const Bone*)(chunks + h.chunks);
            const char* const vertices = (const char*)(bones + h.bones);
            const unsigned short* const indices =
                (const unsigned short*)(vertices + h.vertices * kVertexSize);
            g_bones = int(h.bones);
            if (!learn(bones))
            {
                log("arms: not the skeleton we know");
                return false;
            }
            g_vertices.resize(h.vertices);
            for (unsigned i = 0; i < h.vertices; ++i)
            {
                const char* const s = vertices + i * kVertexSize;
                Vertex& v = g_vertices[i];
                unsigned short p[4], uv[2];
                unsigned t, n;
                memcpy(p, s, 8);
                memcpy(&t, s + 8, 4);
                memcpy(&n, s + 16, 4);
                memcpy(uv, s + 20, 4);
                memcpy(v.weight, s + 24, 4);
                memcpy(v.bone, s + 28, 4);
                for (int j = 0; j < 3; ++j)
                    v.at[j] = half(p[j]);
                v.uv[0] = half(uv[0]);
                v.uv[1] = half(uv[1]);
                unpack(n, v.normal);
                unpack(t, v.tangent);
                v.tangent[3] = t >> 30 ? 1.0f : -1.0f;
                for (unsigned char b : v.bone)
                    if (b >= h.bones)
                        return false;
            }
            // A triangle is part of what any of its corners is part of.
            std::vector<unsigned short> list[kLists];
            for (unsigned c = 0; c < h.chunks; ++c)
            {
                const bool body = !strncmp(chunks[c].material, kMesh, sizeof(kMesh) - 1);
                for (unsigned i = chunks[c].first;
                     i + 2 < chunks[c].first + chunks[c].count && i + 2 < h.indices; i += 3)
                {
                    bool hand = false, arm = false;
                    for (int k = 0; k < 3; ++k)
                    {
                        if (indices[i + k] >= h.vertices)
                            return false;
                        const Vertex& v = g_vertices[indices[i + k]];
                        for (int w = 0; w < 4; ++w)
                            if (v.weight[w])
                            {
                                hand = hand || hand_bone(v.bone[w]);
                                arm = arm || g_part[v.bone[w]] >= Arm;
                            }
                    }
                    for (int k = 0; k < 3; ++k)
                    {
                        if (body && hand)
                            list[OfHands].push_back(indices[i + k]);
                        if (body && (arm || hand))
                            list[OfArms].push_back(indices[i + k]);
                        list[body ? OfBody : OfHead].push_back(indices[i + k]);
                    }
                }
            }
            g_indices.clear();
            for (int i = 0; i < kLists; ++i)
            {
                g_first[i] = unsigned(g_indices.size());
                g_indices.insert(g_indices.end(), list[i].begin(), list[i].end());
            }
            g_first[kLists] = unsigned(g_indices.size());
            log("arms: %s body, %u bones, triangles: hands %u, arms %u, all %u",
                g_model ? "free" : "Redux's", h.bones, unsigned(list[OfHands].size() / 3),
                unsigned(list[OfArms].size() / 3),
                unsigned((list[OfBody].size() + list[OfHead].size()) / 3));
            return !list[OfHands].empty();
        }

        bool loaded()
        {
            const int wanted = g_there[0] && (!config().body_free || !g_there[1]) ? 0 : 1;
            if (!g_tried || wanted != g_model)
            {
                g_tried = true;
                g_model = wanted;
                arms_release();
                g_indices.clear();
                static bool moves = false;
                if (!moves && !moves_load(read(std::wstring(exe_dir()) + kMoves)))
                    log("arms: no animations, HardResetVR\\moves.bin is missing or wrong");
                moves = true;
                if (!load())
                    g_indices.clear();
            }
            return !g_indices.empty();
        }

        // A DXT1 picture with its smaller copies, as the tool writes them.
        IDirect3DTexture9* picture(IDirect3DDevice9* dev, const wchar_t* of, const wchar_t* kind)
        {
            const std::vector<char> file = read(path((std::wstring(of) + kind + L".dds").c_str()));
            if (file.size() < 128 || memcmp(file.data(), "DDS ", 4))
                return nullptr;
            unsigned h[32];
            memcpy(h, file.data(), sizeof(h));
            const unsigned height = h[3], width = h[4], levels = max(h[7], 1u), format = h[21];
            const unsigned block = format == D3DFMT_DXT1 ? 8 : 16;
            IDirect3DTexture9* t = nullptr;
            if (width > 8192 || height > 8192 || levels > 14 ||
                (format != D3DFMT_DXT1 && format != D3DFMT_DXT5) ||
                FAILED(dev->CreateTexture(width, height, levels, 0, D3DFORMAT(format),
                                          D3DPOOL_MANAGED, &t, nullptr)))
                return nullptr;
            size_t at = 128;
            for (unsigned l = 0; l < levels; ++l)
            {
                const unsigned across = (max(width >> l, 1u) + 3) / 4;
                const unsigned rows = (max(height >> l, 1u) + 3) / 4;
                D3DLOCKED_RECT r{};
                if (at + size_t(across) * rows * block > file.size() ||
                    FAILED(t->LockRect(l, &r, nullptr, 0)))
                {
                    t->Release();
                    return nullptr;
                }
                for (unsigned y = 0; y < rows; ++y, at += size_t(across) * block)
                    memcpy((char*)r.pBits + y * r.Pitch, file.data() + at, across * block);
                t->UnlockRect(l);
            }
            return t;
        }

        bool make(IDirect3DDevice9* dev)
        {
            if (g_state)
                return true;
            if (g_device_failed)
                return false;
            g_device_failed = true;
            static const D3DVERTEXELEMENT9 layout[] = {
                { 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
                { 0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0 },
                { 0, 24, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TANGENT, 0 },
                { 0, 40, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 },
                { 0, 48, D3DDECLTYPE_UBYTE4N, 0, D3DDECLUSAGE_BLENDWEIGHT, 0 },
                { 0, 52, D3DDECLTYPE_UBYTE4, 0, D3DDECLUSAGE_BLENDINDICES, 0 },
                D3DDECL_END() };
            const UINT vs = UINT(g_vertices.size() * sizeof(Vertex));
            const UINT is = UINT(g_indices.size() * 2);
            void* to = nullptr;
            bool ok = SUCCEEDED(dev->CreateVertexDeclaration(layout, &g_layout)) &&
                SUCCEEDED(dev->CreateVertexShader((const DWORD*)kArmsPlace, &g_place)) &&
                SUCCEEDED(dev->CreatePixelShader((const DWORD*)kArmsNormals, &g_normals)) &&
                SUCCEEDED(dev->CreatePixelShader((const DWORD*)kArmsColours, &g_colours)) &&
                SUCCEEDED(dev->CreateVertexBuffer(vs, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED,
                                                  &g_vb, nullptr)) &&
                SUCCEEDED(dev->CreateIndexBuffer(is, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                                 D3DPOOL_MANAGED, &g_ib, nullptr));
            if (ok && SUCCEEDED(g_vb->Lock(0, vs, &to, 0)))
            {
                memcpy(to, g_vertices.data(), vs);
                g_vb->Unlock();
            }
            if (ok && SUCCEEDED(g_ib->Lock(0, is, &to, 0)))
            {
                memcpy(to, g_indices.data(), is);
                g_ib->Unlock();
            }
            static const wchar_t* const kinds[4] = { L"d", L"n", L"s", L"e" };
            const Model& m = kModels[g_model];
            for (int i = 0; ok && i < 4; ++i)
                ok = (g_picture[0][i] = picture(dev, m.skin, kinds[i])) != nullptr &&
                     (!m.head || (g_picture[1][i] = picture(dev, m.head, kinds[i])) != nullptr);
            ok = ok && SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &g_state));
            if (!ok)
            {
                log("arms: could not be made; is a file missing in HardResetVR\\%s?",
                    g_model ? "body_free" : "body");
                arms_release();
            }
            g_device_failed = !ok;
            return ok;
        }

        // A finger's bone, bent into the palm.
        void bend(const Mat rest, float degrees, Mat out)
        {
            const float a = degrees * 0.0174533f, c = cosf(a), s = sinf(a);
            Mat m;
            memcpy(m, rest, sizeof(m));
            for (int j = 0; j < 3; ++j)
            {
                m[0][j] = c * rest[0][j] + s * rest[1][j];
                m[1][j] = c * rest[1][j] - s * rest[0][j];
            }
            memcpy(out, m, sizeof(m));
        }

        // A place in the gun's axes from the game's eye, in the world. `ours`:
        // where it is with the gun unmoved in the hand, whatever is set.
        void on_gun_at(const HeldGun& held, const float* at, float* out, bool ours = false)
        {
            static const Config rest;
            const Config& c = ours ? rest : config();
            const float hold[3] = { c.gun_x, c.gun_y, c.gun_z };
            for (int j = 0; j < 3; ++j)
            {
                out[j] = held.grip[j];
                for (int i = 0; i < 3; ++i)
                    out[j] += (at[i] - hold[i]) * held.scale * held.gun[i][j];
            }
        }

        // The hand bone of the other hand, which holds the gun from below, as
        // far along it as the palm is.
        void under_hand(int s, const HeldGun& held, const float* palm, Mat hand)
        {
            const Config& c = config();
            const float in = s ? -1.0f : 1.0f;
            const Mat& g = held.gun;
            float along = 0, at[3];
            for (int j = 0; j < 3; ++j)
                along += (palm[j] - held.grip[j]) * g[1][j];
            along = c.gun_y + along / fmaxf(held.scale, 0.1f);
            const float place[3] = { kUnder[0], fmaxf(kUnder[1], fminf(kUnder[2], along)),
                                     kUnder[3] };
            on_gun_at(held, place, at);
            const float a = kUnderTurn * 0.0174533f, cs = cosf(a), sn = sinf(a);
            for (int j = 0; j < 3; ++j)
            {
                hand[0][j] = cs * g[1][j] + in * sn * g[0][j];
                hand[1][j] = g[2][j];
            }
            cross(hand[0], hand[1], hand[2]);
            for (int j = 0; j < 3; ++j)
                hand[3][j] = at[j] - (kPalm[0] * hand[0][j] + kPalm[1] * hand[1][j]) * g_size;
            hand[0][3] = hand[1][3] = hand[2][3] = 0;
            hand[3][3] = 1;
        }

        // The hand bone on the gun's handle. The hand stays on the controller
        // when the settings move the gun, so that one can be put into the
        // other; seen from outside it goes with the gun.
        void gun_hand(int s, const HeldGun& held, Mat hand)
        {
            const float in = s ? -1.0f : 1.0f;      // the way the palm faces
            const float a = kHandleDown * 0.0174533f, cs = cosf(a), sn = sinf(a);
            const Mat& g = held.gun;
            float handle[3];
            on_gun_at(held, kHandle, handle, !held.third);
            for (int j = 0; j < 3; ++j)
            {
                hand[0][j] = cs * g[1][j] - sn * g[2][j];
                hand[1][j] = in * g[0][j];
            }
            cross(hand[0], hand[1], hand[2]);
            for (int j = 0; j < 3; ++j)
                hand[3][j] = handle[j] - kPalm[0] * g_size * hand[0][j] -
                             (kPalm[1] * g_size + kHandleHalf * held.scale) * hand[1][j];
            hand[0][3] = hand[1][3] = hand[2][3] = 0;
            hand[3][3] = 1;
        }

        float seconds()
        {
            static LARGE_INTEGER freq{}, last{};
            LARGE_INTEGER now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&now);
            const float dt = float(double(now.QuadPart - last.QuadPart) / double(freq.QuadPart));
            last = now;
            return fminf(dt, 0.1f);
        }

        float wrap(float a) { return atan2f(sinf(a), cosf(a)); }

        // The body faces where the head does, but not with each glance.
        // `heading`: where the room faces, which turns all of it.
        float face(float look, float heading, const float* at, float dt)
        {
            if (!g_was)
                g_facing = look;
            else
                g_facing += wrap(heading - g_last_heading);
            g_last_heading = heading;
            const float x = at[0] - g_last_at[0], y = at[1] - g_last_at[1];
            const bool walks = x * x + y * y > 0.25f * dt * dt;
            memcpy(g_last_at, at, sizeof(g_last_at));
            const float off = wrap(look - g_facing);
            g_turning = fabsf(off) > (g_turning || walks ? 0.05f : 0.6f);
            if (g_turning)
                g_facing += off * (1 - expf(-dt / 0.25f));
            return g_facing;
        }

        // The shortest turn from one direction to another, one metre long each.
        void between(const float* a, const float* b, float m[3][3])
        {
            float v[3];
            cross(a, b, v);
            const float c = dot(a, b), k = 1 / fmaxf(1 + c, 1e-4f);
            const float skew[3][3] = { { 0, v[2], -v[1] }, { -v[2], 0, v[0] }, { v[1], -v[0], 0 } };
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    m[i][j] = (i == j ? c : 0.0f) + skew[i][j] + v[i] * v[j] * k;
        }

        // Bends a leg until its foot is there, or as near as it gets.
        void leg_reach(int s, const float* target, const float* ahead)
        {
            const int* const b = g_leg[s];
            float was[kLegJoints][3], is[kLegJoints][3], u0[3], f0[3], u1[3], f1[3], to[3], pole[3];
            for (int j = 0; j < kLegJoints; ++j)
                memcpy(was[j], g_to[b[j]][3], 12);
            memcpy(is[Hip], was[Hip], 12);
            for (int j = 0; j < 3; ++j)
            {
                u0[j] = was[Knee][j] - was[Hip][j];
                f0[j] = was[Foot][j] - was[Knee][j];
                to[j] = target[j] - was[Hip][j];
                pole[j] = u0[j] + 0.15f * ahead[j];     // it bends as it does already
            }
            const float upper = unit(u0), lower = unit(f0);
            const float d = fmaxf(fminf(unit(to), (upper + lower) * 0.999f),
                                  fabsf(upper - lower) + 0.02f);
            const float k = dot(pole, to);
            for (int j = 0; j < 3; ++j)
                pole[j] -= k * to[j];
            unit(pole);
            const float along = (upper * upper - lower * lower + d * d) / (2 * d);
            const float aside = sqrtf(fmaxf(upper * upper - along * along, 0));
            for (int j = 0; j < 3; ++j)
            {
                is[Knee][j] = is[Hip][j] + to[j] * along + pole[j] * aside;
                is[Foot][j] = is[Hip][j] + to[j] * d;
                u1[j] = is[Knee][j] - is[Hip][j];
                f1[j] = is[Foot][j] - is[Knee][j];
            }
            unit(u1);
            unit(f1);
            float turn[kLegJoints][3][3] = { {}, {}, { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };
            between(u0, u1, turn[Hip]);
            between(f0, f1, turn[Knee]);
            for (int i = 0; i < g_bones; ++i)
            {
                const int on = g_on_leg[i] - s * kLegJoints;
                if (g_on_leg[i] < 0 || on < 0 || on >= kLegJoints)
                    continue;
                Mat m;
                memcpy(m, g_to[i], sizeof(m));
                for (int j = 0; j < 3; ++j)
                    m[3][j] -= was[on][j];
                for (int r = 0; r < 4; ++r)
                    for (int j = 0; j < 3; ++j)
                        g_to[i][r][j] = m[r][0] * turn[on][0][j] + m[r][1] * turn[on][1][j] +
                                        m[r][2] * turn[on][2][j] + (r == 3 ? is[on][j] : 0);
            }
        }

        // All of the body, on its feet: it walks as the player moves, and its
        // knees bend for a head that is lower. `neck`: where that has to be in
        // first person.
        void stand(const HeldGun& held, float look, const float* neck, float dt, Mat world)
        {
            const float c = world[0][0], n = world[0][1];
            Moving m{};
            m.velocity[0] = (held.velocity[0] * c + held.velocity[1] * n) / g_size;
            m.velocity[1] = (held.velocity[1] * c - held.velocity[0] * n) / g_size;
            m.in_air = held.in_air;
            m.dead = held.dead;
            if (!g_was)
                moves_restart();
            moves_step(m, dt);
            Bearing b{};
            b.back = held.third ? 1.0f : 0.35f;
            if (held.third)
            {
                b.twist = fmaxf(-0.9f, fminf(0.9f, wrap(look - g_facing)));
                b.nod = held.nod * 0.8f;
                b.lean = -held.nod * 0.25f;
            }
            moves_pose(g_from, b, g_pose);
            memcpy(world[3], held.feet, 12);
            const float* const top = g_pose[g_neck_bone][3];
            const auto under = [&] {
                if (held.third)
                    return;
                world[3][0] = neck[0] - (top[0] * c - top[1] * n);
                world[3][1] = neck[1] - (top[0] * n + top[1] * c);
            };
            under();
            float feet[2][3];
            for (int s = 0; s < 2; ++s)
            {
                const float* const f = g_pose[g_leg[s][Foot]][3];
                for (int j = 0; j < 3; ++j)
                    feet[s][j] = f[0] * world[0][j] + f[1] * world[1][j] + f[2] * world[2][j] +
                                 world[3][j];
            }
            const float high = held.third ? world[3][2] + top[2] - held.ducked : neck[2];
            const float ducked = world[3][2] + top[2] - high;
            if (ducked > 0.12f && !held.dead)
            {
                b.lean += fminf((ducked - 0.12f) * 0.8f, 0.6f);
                moves_pose(g_from, b, g_pose);
                under();
            }
            // The hips go down with the head, but not below the ground.
            float lower = held.dead ? 0 : high - (world[3][2] + top[2]);
            const float hips = g_pose[g_leg[0][Hip]][3][2];
            const float most = 0.25f * g_size - hips, all = fminf(lower - most, 0);
            world[3][2] += lower;
            for (int i = 0; i < g_bones; ++i)
                mul(g_pose[i], world, g_to[i]);
            for (int s = 0; s < 2 && !held.dead; ++s)
            {
                if (held.in_air)
                    feet[s][2] += lower;
                else if (!held.third)
                    feet[s][2] += all;
                leg_reach(s, feet[s], world[1]);
            }
        }
    }

    bool arms_found()
    {
        // Asked by the menu, also while the tool may be at work.
        static DWORD at = 0;
        static bool found = false;
        const DWORD now = GetTickCount();
        if (!at || now - at > 1000)
        {
            at = now | 1;
            for (int i = 0; i < 2; ++i)
            {
                const std::wstring name = std::wstring(exe_dir()) + kModels[i].folder + L"body.bin";
                const bool there = GetFileAttributesW(name.c_str()) != INVALID_FILE_ATTRIBUTES;
                if (there && !g_there[i])
                    g_tried = g_device_failed = false;
                g_there[i] = there;
            }
            found = g_there[0] || g_there[1];
        }
        return found;
    }

    bool arms_own() { return arms_found() && g_there[0]; }

    bool arms_shown() { return g_ready; }
    void arms_off() { g_ready = g_was = false; }

    void arms_frame(IDirect3DDevice9* dev, const HeldGun& held, const Mat base, const VrView& v)
    {
        g_ready = false;
        const float dt = seconds();
        const int mode = held.third ? Whole : config().body;
        if (mode == NoBody || !arms_found() || !loaded() || !make(dev))
        {
            g_was = false;
            return;
        }
        const float scale = config().world_scale;
        resize(held.third ? 1.0f : scale);
        const int gun = config().left_handed ? 0 : 1;
        Mat head, flat;
        mul(v.head, base, head);
        camera_level(head, flat);
        const float look = held.third ? held.facing : atan2f(flat[2][0], -flat[2][1]);
        const float facing = face(look, held.third ? 0 : atan2f(base[0][1], base[0][0]),
                                  held.third ? held.feet : head[3], dt);

        // The neck is below and behind the eyes.
        const float c = cosf(facing), n = sinf(facing);
        Mat world = { { c, n, 0, 0 }, { -n, c, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
        const float* const eyes = kModels[g_model].eyes;
        const float* const skull = g_from[g_head_bone][3];
        float under[3];
        for (int j = 0; j < 3; ++j)
            under[j] = head[3][j] + ((eyes[0] - skull[1] / g_size) * head[2][j] -
                                     (eyes[1] - skull[2] / g_size) * head[1][j]) * scale;
        if (mode == Whole)
        {
            // Where its neck begins. That bends over all its length: looking
            // down takes the eyes forward, off the chest.
            const float* const joint = g_from[g_neck_bone][3];
            const float nod = asinf(fmaxf(-1.0f, fminf(1.0f, -head[2][2])));
            const float back = eyes[0] * scale - joint[1];
            const float down = eyes[1] * scale - joint[2];
            const float level = back * cosf(nod * kNodAhead) - down * sinf(nod * kNodAhead);
            under[0] = head[3][0] + level * flat[2][0];
            under[1] = head[3][1] + level * flat[2][1];
            under[2] = head[3][2] - down * cosf(nod * kNodDown) - back * sinf(nod * kNodDown);
            stand(held, look, under, dt, world);
        }
        else
        {
            const float* const neck = g_from[g_head_bone][3];
            for (int j = 0; j < 3; ++j)
                world[3][j] = under[j] - (neck[0] * world[0][j] + neck[1] * world[1][j] +
                                          neck[2] * world[2][j]);
            for (int i = 0; i < g_bones; ++i)
                mul(g_from[i], world, g_to[i]);
        }
        g_was = true;

        bool on_gun[2], there[2];
        for (int s = 0; s < 2; ++s)
        {
            Mat& hand = g_to[g_joint[s][Hand]];
            on_gun[s] = held.there && s == gun && !held.dead;
            // On the barrel it goes with the gun, which is this frame's. Seen
            // from outside it is always there.
            const bool with_gun = s != gun && (two_hands_grip() || held.third);
            there[s] = held.third ? held.there && !held.dead
                                  : on_gun[s] || (with_gun ? held.palm_ok[s] : v.hand_valid[s]);
            if (!there[s])
                continue;
            if (on_gun[s])
                gun_hand(s, held, hand);
            else if (held.third)
                under_hand(s, held, held.grip, hand);
            else
            {
                Mat palm;
                mul(with_gun ? held.palm[s] : v.palm[s], base, palm);
                if (with_gun && held.there)
                    under_hand(s, held, palm[3], hand);
                else
                    empty_hand(s, palm, config().hand_lean, scale, hand);
            }
            const float sign = s ? 1.0f : -1.0f;
            const float outwards[3] = { world[0][0] * sign, world[0][1] * sign, 0 };
            arm_reach(g_joint[s], g_from, g_to, outwards, world[1]);
        }

        const VrInput in = vr_input();
        for (int i = 0; i < g_bones; ++i)
        {
            const int s = g_side[i];
            if (s < 0 || g_part[i] < Fingers || g_part[i] == Cuff)
                continue;
            const bool index = g_part[i] == Index;
            float close = 1;
            if (!on_gun[s])
                close = !there[s] ? 0.25f : two_hands_grip() || held.third ? kCup
                      : g_part[i] == Thumb ? 0.3f
                      : 0.15f + 0.85f * (index ? in.trigger[s] : in.squeeze[s]);
            const float* const by = g_part[i] == Thumb ? kThumb
                                  : index && on_gun[s] ? kTrigger : kClose;
            const float pull = index && on_gun[s] ? 1 + 0.4f * in.trigger[s] : 1;
            Mat rel;
            bend(g_rest[i], by[g_finger[i]] * close * pull, rel);
            mul(rel, g_to[g_up[i]], g_to[i]);
        }

        // What is not shown shrinks to a point inside: just behind the wrist,
        // in the shoulder, or in the neck.
        g_drawn = mode;
        g_heads = held.third;
        for (int i = 0; i < g_bones; ++i)
        {
            float* const out = g_shown + i * 12;
            const int s = g_side[i] < 0 ? gun : g_side[i];
            const bool keep = mode == Whole ? held.third || (!g_on_head[i] && i != g_neck_bone)
                            : g_side[i] >= 0 && (mode == Hands ? there[s] && hand_bone(i)
                                                               : g_part[i] >= Arm);
            if (keep)
            {
                Mat bind, m;
                memcpy(bind, g_bind[i], sizeof(bind));
                for (int r = 0; r < 4; ++r)
                    for (int j = 0; j < 3; ++j)
                        bind[r][j] *= g_size;
                mul(bind, g_to[i], m);
                for (int j = 0; j < 3; ++j)
                    for (int r = 0; r < 4; ++r)
                        out[j * 4 + r] = m[r][j];
                continue;
            }
            const Mat& to = g_to[mode == Whole ? g_neck_bone
                                               : g_joint[s][mode == Hands ? Hand : UpperArm]];
            memset(out, 0, 48);
            for (int j = 0; j < 3; ++j)
                out[j * 4 + 3] = to[3][j] - (mode == Hands ? kWrist * scale * to[0][j] : 0);
        }
        g_ready = true;
    }

    void arms_draw(IDirect3DDevice9* dev, bool colours, const Mat view, const Mat view_proj)
    {
        if (!g_ready || !g_state || FAILED(g_state->Capture()))
            return;
        // As the engine draws what is solid. It may not have set that yet: the
        // first draw can be one that ignores depth. The stencil is set: with it
        // the engine marks what its lights fall on.
        const DWORD states[][2] = {
            { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, !colours },
            { D3DRS_ZFUNC, DWORD(colours ? D3DCMP_EQUAL : D3DCMP_LESSEQUAL) },
            { D3DRS_CULLMODE, D3DCULL_CW }, { D3DRS_ALPHATESTENABLE, FALSE },
            { D3DRS_ALPHABLENDENABLE, FALSE },
            { D3DRS_SCISSORTESTENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 15 } };
        for (const auto& s : states)
            dev->SetRenderState(D3DRENDERSTATETYPE(s[0]), s[1]);
        dev->SetVertexDeclaration(g_layout);
        dev->SetStreamSource(0, g_vb, 0, sizeof(Vertex));
        dev->SetStreamSourceFreq(0, 1);
        dev->SetIndices(g_ib);
        dev->SetVertexShader(g_place);
        dev->SetPixelShader(colours ? g_colours : g_normals);
        float m[7][4];
        for (int i = 0; i < 4; ++i)
            for (int r = 0; r < 4; ++r)
            {
                m[i][r] = view_proj[r][i];
                if (i < 3)
                    m[4 + i][r] = view[r][i];
            }
        dev->SetVertexShaderConstantF(0, m[0], 7);
        dev->SetVertexShaderConstantF(28, g_shown, UINT(g_bones * 3));
        if (colours)
        {
            const float how[4] = { 2, 2, 0, 0 };
            dev->SetPixelShaderConstantF(10, how, 1);
        }
        const auto draw = [&](List list, IDirect3DTexture9* const* pictures) {
            static const DWORD places[4] = { 0, 4, 2, 6 };
            for (int i = 0; i < 4; ++i)
                if (colours != (i == 1))
                {
                    dev->SetTexture(places[i], pictures[i]);
                    dev->SetSamplerState(places[i], D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
                    dev->SetSamplerState(places[i], D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
                    dev->SetSamplerState(places[i], D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
                    dev->SetSamplerState(places[i], D3DSAMP_MAXANISOTROPY, 4);
                    dev->SetSamplerState(places[i], D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                    dev->SetSamplerState(places[i], D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
                }
            if (g_first[list + 1] > g_first[list])
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, UINT(g_vertices.size()),
                                          g_first[list], (g_first[list + 1] - g_first[list]) / 3);
        };
        draw(g_drawn == Hands ? OfHands : g_drawn == Arms ? OfArms : OfBody, g_picture[0]);
        if (g_heads && g_picture[1][0])
            draw(OfHead, g_picture[1]);
        g_state->Apply();
    }

    void arms_release()
    {
        const auto drop = [](auto*& p) {
            if (p)
                p->Release();
            p = nullptr;
        };
        drop(g_vb);
        drop(g_ib);
        drop(g_layout);
        drop(g_place);
        drop(g_normals);
        drop(g_colours);
        for (auto& of : g_picture)
            for (auto& t : of)
                drop(t);
        drop(g_state);
        g_device_failed = false;
        g_ready = false;
    }
}
