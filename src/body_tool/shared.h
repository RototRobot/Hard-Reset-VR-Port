// Between hrvr_get_body.exe and its helper inside Hard Reset Redux.
#pragma once

#include <windows.h>

namespace hrvr_body
{
    const wchar_t kShareName[] = L"Local\\hrvr_get_body";
    // hr.x64.exe's own build time: the same game, built twice.
    const DWORD kGog = 0x579719BE, kSteam = 0x57971AE6;

    enum State : LONG { Waiting, Working, Done, Failed };
    struct Share
    {
        volatile LONG state;
        char message[256];
        wchar_t folder[MAX_PATH];           // where the files go
    };

    // body.bin: the header, then chunks, bones, vertices, indices.
    const unsigned kMagic = 0x42565248;     // "HRVB"
    const unsigned kVersion = 1;
    struct Header { unsigned magic, version, chunks, bones, vertices, indices; };
    struct Chunk
    {
        unsigned first, count;              // indices
        char material[56];                  // the material's name, no folder
    };
    struct Bone
    {
        char name[32];
        int parent;
        float move[4], turn[4], scale[4];   // at rest, to the parent
        float bind[16];                     // from the mesh to the bone
    };
    // Skinned vertices as the game has them, 32 bytes: 4 half floats place;
    // tangent, colour, normal (4 bytes each); 2 half floats texture place;
    // 4 bytes weights; 4 bytes bones.
    const unsigned kVertexSize = 32;
}
