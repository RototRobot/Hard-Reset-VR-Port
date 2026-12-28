// Redux's dial with health and ammunition is drawn with a shader of its own
// that says it is nearer than anything (depth 0), so an arm in front of it is
// behind it all the same. The game's shader is kept, and a copy of it is made
// that leaves the depth to the shape; the setting has the choice of the two.
#include "redux.h"
#include "../common/config.h"
#include "../common/log.h"

#include <d3d11.h>
#include <cstring>
#include <map>
#include <vector>

namespace hrvr
{
    namespace
    {
        const uintptr_t kCreateCall = game(0x14013F94B), kCreate = game(0x140334090);   // CShaderW32::Create
        const uintptr_t kSetShader = game(0x140348FC0);       // CGFXDriverW32::SetShader
        const uintptr_t kDevice = game(0x140C88C90);          // GGFXDriver

        struct Shader { ID3D11VertexShader* vs; ID3D11PixelShader* ps; };
        struct Bytes { unsigned vs_size, ps_size; const void* vs; const void* ps; };

        typedef std::vector<unsigned> Words;

        // The game's shaders that say so, and what they are without it: made
        // when first wanted, as there are many and few are ever drawn with.
        struct Other { Words blob; ID3D11PixelShader* ps = nullptr; };
        std::map<ID3D11PixelShader*, Other> g_others;
        SRWLOCK g_lock = SRWLOCK_INIT;

        // The sum a compiled shader carries: MD5's steps with an ending of
        // its own.
        void md5(unsigned h[4], const unsigned char* block)
        {
            static const unsigned char turn[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
            static const unsigned add[64] = {
                0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
                0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
                0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
                0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
                0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
                0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
                0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
                0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
            unsigned m[16];
            memcpy(m, block, 64);
            unsigned a = h[0], b = h[1], c = h[2], d = h[3];
            for (int i = 0; i < 64; ++i)
            {
                unsigned f;
                int k;
                switch (i / 16)
                {
                case 0:  f = (b & c) | (~b & d); k = i; break;
                case 1:  f = (d & b) | (~d & c); k = (5 * i + 1) & 15; break;
                case 2:  f = b ^ c ^ d;          k = (3 * i + 5) & 15; break;
                default: f = c ^ (b | ~d);       k = (7 * i) & 15; break;
                }
                const unsigned x = a + f + add[i] + m[k];
                const int r = turn[i / 16 * 4 + i % 4];
                a = d;
                d = c;
                c = b;
                b += x << r | x >> (32 - r);
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
        }

        void checksum(const Words& blob, unsigned h[4])
        {
            const unsigned char* p = (const unsigned char*)&blob[5];    // after the sum itself
            size_t left = blob.size() * 4 - 20;
            const unsigned bits = unsigned(left * 8), end = bits >> 2 | 1;
            static const unsigned start[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
            memcpy(h, start, 16);
            for (; left >= 64; left -= 64, p += 64)
                md5(h, p);
            unsigned char last[64] = {};
            if (left >= 56)
            {
                memcpy(last, p, left);
                last[left] = 0x80;
                md5(h, last);
                memset(last, 0, 64);
                memcpy(last, &bits, 4);
            }
            else
            {
                memcpy(last, &bits, 4);
                memcpy(last + 4, p, left);
                last[4 + left] = 0x80;
            }
            memcpy(last + 60, &end, 4);
            md5(h, last);
        }

        const unsigned* seek(const unsigned* from, const unsigned* to, const unsigned* what, size_t n)
        {
            for (; from + n <= to; ++from)
                if (!memcmp(from, what, n * 4))
                    return from;
            return nullptr;
        }

        // The same shader without its "depth is 0"; false: it has none.
        bool without_depth(const void* data, unsigned size, Words& out)
        {
            static const unsigned kDeclare[] = { 0x02000065, 0x0000C001 };                      // dcl_output oDepth
            static const unsigned kNearest[] = { 0x04000036, 0x0000C001, 0x00004001, 0 };       // mov oDepth, l(0)
            if (!data || size < 64 || size % 4 || memcmp(data, "DXBC", 4))
                return false;
            Words in(size / 4);
            memcpy(in.data(), data, size);
            const unsigned count = in[7];
            if (in[6] != size || count > 16 || 8 + count > in.size())
                return false;
            out.assign(in.begin(), in.begin() + 8 + count);
            bool code = false, name = false;
            for (unsigned i = 0; i < count; ++i)
            {
                const unsigned at = in[8 + i] / 4;
                if (in[8 + i] % 4 || at + 2 > in.size())
                    return false;
                const unsigned words = in[at + 1] / 4;
                if (in[at + 1] % 4 || words > in.size() - at - 2)
                    return false;
                Words part(in.begin() + at, in.begin() + at + 2 + words);
                if ((!memcmp(&part[0], "SHDR", 4) || !memcmp(&part[0], "SHEX", 4)) && words > 2)
                {
                    const unsigned* const b = part.data() + 4;
                    const unsigned* const e = part.data() + part.size();
                    const unsigned* const d = seek(b, e, kDeclare, 2);
                    const unsigned* const m = d ? seek(d, e, kNearest, 4) : nullptr;
                    if (!m)
                        return false;
                    const size_t dd = d - part.data(), mm = m - part.data();
                    part.erase(part.begin() + mm, part.begin() + mm + 4);
                    part.erase(part.begin() + dd, part.begin() + dd + 2);
                    part[1] -= 24;
                    part[3] -= 6;
                    code = true;
                }
                else if (!memcmp(&part[0], "OSGN", 4) && words >= 8)
                {
                    // Eight bytes, then 24 for each output, the depth's last.
                    const unsigned n = part[2];
                    if (n < 2 || n > 8 || 4 + n * 6 > part.size())
                        return false;
                    const unsigned text = part[4 + (n - 1) * 6];
                    if (text + 8 > words * 4 || _strnicmp((const char*)&part[2] + text, "SV_Depth", 8))
                        return false;
                    part[2] = n - 1;
                    name = true;
                }
                out[8 + i] = unsigned(out.size() * 4);
                out.insert(out.end(), part.begin(), part.end());
            }
            if (!code || !name)
                return false;
            out[6] = unsigned(out.size() * 4);
            checksum(out, &out[1]);
            return true;
        }

        void create(Shader* shader, const Bytes* bytes)
        {
            ((void (*)(Shader*, const Bytes*))kCreate)(shader, bytes);
            Words blob;
            const bool forced = shader->ps && without_depth(bytes->ps, bytes->ps_size, blob);
            AcquireSRWLockExclusive(&g_lock);
            g_others.erase(shader->ps);         // an old one's place in memory
            if (forced)
                g_others[shader->ps].blob.swap(blob);
            ReleaseSRWLockExclusive(&g_lock);
        }

        ID3D11PixelShader* by_depth(ID3D11PixelShader* ps)
        {
            AcquireSRWLockExclusive(&g_lock);
            const auto it = g_others.find(ps);
            ID3D11PixelShader* other = nullptr;
            if (it != g_others.end())
            {
                Other& o = it->second;
                if (!o.blob.empty())
                {
                    const HRESULT hr = (*(ID3D11Device**)kDevice)->CreatePixelShader(
                        o.blob.data(), o.blob.size() * 4, nullptr, &o.ps);
                    if (FAILED(hr))
                        log("dial: no shader that goes by depth (%08lX)", hr);
                    Words().swap(o.blob);
                }
                other = o.ps;
            }
            ReleaseSRWLockExclusive(&g_lock);
            return other;
        }
    }

    void dial_piece(const void* shader, const void* what)
    {
        // What is in the hands: solid, then lit, then the glass and the figures.
        const int group = *(const int*)((const char*)what + 0x1C);
        if (config().dial_on_top || (group != 5 && group != 16 && group != 30))
            return;
        Shader s = *(const Shader*)shader;
        if ((s.ps = by_depth(s.ps)) != nullptr)
            ((void (*)(void*, const Shader*))kSetShader)((void*)kDevice, &s);
    }

    bool dial_install() { return patch_call(kCreateCall, kCreate, (void*)create); }
}
