#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "map_editor_pc.h"
#include "../fs_pc.h"
#include "../pc_story_mod.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>

extern "C" {
#include "main/fileinfo.h"
}

#ifndef SH_QT_EDITOR
#include "imgui.h"
#include "imgui_internal.h"
#endif
#include "cgltf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <fstream>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

#ifndef SH_QT_EDITOR
// ---------------------------------------------------------------------------
// Minimal OpenGL + SDL2 backend for Dear ImGui (self-contained)
// ---------------------------------------------------------------------------
GLuint g_FontTexture = 0;

void ImGui_GL_CreateFontsTexture() {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    GLint last_texture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &last_texture);
    glGenTextures(1, &g_FontTexture);
    glBindTexture(GL_TEXTURE_2D, g_FontTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    io.Fonts->SetTexID((ImTextureID)(intptr_t)g_FontTexture);
    glBindTexture(GL_TEXTURE_2D, last_texture);
}

void ImGui_GL_RenderDrawData(ImDrawData* draw_data) {
    int fb_width = (int)(draw_data->DisplaySize.x * draw_data->FramebufferScale.x);
    int fb_height = (int)(draw_data->DisplaySize.y * draw_data->FramebufferScale.y);
    if (fb_width <= 0 || fb_height <= 0) return;

    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_TRANSFORM_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_TEXTURE_2D);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    glViewport(0, 0, (GLsizei)fb_width, (GLsizei)fb_height);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(draw_data->DisplayPos.x, draw_data->DisplayPos.x + draw_data->DisplaySize.x,
            draw_data->DisplayPos.y + draw_data->DisplaySize.y, draw_data->DisplayPos.y, -1.0f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    ImVec2 clip_off = draw_data->DisplayPos;
    ImVec2 clip_scale = draw_data->FramebufferScale;

    for (int n = 0; n < draw_data->CmdListsCount; n++) {
        const ImDrawList* cmd_list = draw_data->CmdLists[n];
        const ImDrawVert* vtx_buffer = cmd_list->VtxBuffer.Data;
        const ImDrawIdx* idx_buffer = cmd_list->IdxBuffer.Data;

        glVertexPointer(2, GL_FLOAT, sizeof(ImDrawVert), (const GLvoid*)((const char*)vtx_buffer + offsetof(ImDrawVert, pos)));
        glTexCoordPointer(2, GL_FLOAT, sizeof(ImDrawVert), (const GLvoid*)((const char*)vtx_buffer + offsetof(ImDrawVert, uv)));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(ImDrawVert), (const GLvoid*)((const char*)vtx_buffer + offsetof(ImDrawVert, col)));
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);

        for (int cmd_i = 0; cmd_i < cmd_list->CmdBuffer.Size; cmd_i++) {
            const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[cmd_i];
            if (pcmd->UserCallback) {
                pcmd->UserCallback(cmd_list, pcmd);
            } else {
                ImVec4 clip_rect;
                clip_rect.x = (pcmd->ClipRect.x - clip_off.x) * clip_scale.x;
                clip_rect.y = (pcmd->ClipRect.y - clip_off.y) * clip_scale.y;
                clip_rect.z = (pcmd->ClipRect.z - clip_off.x) * clip_scale.x;
                clip_rect.w = (pcmd->ClipRect.w - clip_off.y) * clip_scale.y;

                if (clip_rect.x < fb_width && clip_rect.y < fb_height && clip_rect.z >= 0.0f && clip_rect.w >= 0.0f) {
                    glScissor((int)clip_rect.x, (int)(fb_height - clip_rect.w),
                              (int)(clip_rect.z - clip_rect.x), (int)(clip_rect.w - clip_rect.y));
                    glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t)pcmd->GetTexID());
                    glDrawElements(GL_TRIANGLES, (GLsizei)pcmd->ElemCount,
                                   sizeof(ImDrawIdx) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
                                   idx_buffer + pcmd->IdxOffset);
                }
            }
        }
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

ImGuiKey SDL2KeyToImGuiKey(SDL_Keycode key) {
    switch (key) {
        case SDLK_TAB: return ImGuiKey_Tab;
        case SDLK_LEFT: return ImGuiKey_LeftArrow;
        case SDLK_RIGHT: return ImGuiKey_RightArrow;
        case SDLK_UP: return ImGuiKey_UpArrow;
        case SDLK_DOWN: return ImGuiKey_DownArrow;
        case SDLK_PAGEUP: return ImGuiKey_PageUp;
        case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
        case SDLK_HOME: return ImGuiKey_Home;
        case SDLK_END: return ImGuiKey_End;
        case SDLK_INSERT: return ImGuiKey_Insert;
        case SDLK_DELETE: return ImGuiKey_Delete;
        case SDLK_BACKSPACE: return ImGuiKey_Backspace;
        case SDLK_SPACE: return ImGuiKey_Space;
        case SDLK_RETURN: return ImGuiKey_Enter;
        case SDLK_ESCAPE: return ImGuiKey_Escape;
        case SDLK_a: return ImGuiKey_A;
        case SDLK_c: return ImGuiKey_C;
        case SDLK_d: return ImGuiKey_D;
        case SDLK_f: return ImGuiKey_F;
        case SDLK_g: return ImGuiKey_G;
        case SDLK_q: return ImGuiKey_Q;
        case SDLK_r: return ImGuiKey_R;
        case SDLK_s: return ImGuiKey_S;
        case SDLK_v: return ImGuiKey_V;
        case SDLK_w: return ImGuiKey_W;
        case SDLK_x: return ImGuiKey_X;
        case SDLK_y: return ImGuiKey_Y;
        case SDLK_z: return ImGuiKey_Z;
        case SDLK_F1: return ImGuiKey_F1;
        case SDLK_F2: return ImGuiKey_F2;
        default: return ImGuiKey_None;
    }
}
#endif

// ---------------------------------------------------------------------------
// Editor State (Keklick-style Blender-like Map Editor)
// ---------------------------------------------------------------------------
struct UiRect { float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f; UiRect() {} UiRect(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
enum class GizmoMode { Select, Move, Rotate, Scale };
enum class PartMode { Object, Points, Edges, Faces };
enum class ToolKind {
    None,
    Quad, Box, Plane, Stairs, WallStrip, Polygon,
    Knife, Paint, Eyedropper,
    ColFloor, ColRamp, ColWall, ColCorner,
    Model, Event, Room, WeatherZone, CameraZone,
    Measure
};

struct EditorObject {
    std::string id;
    std::string kind; // "model", "floor", "wall", "camera", "event", "room"
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float rot[3] = {0.0f, 0.0f, 0.0f};
    float scale[3] = {1.0f, 1.0f, 1.0f};
    bool visible = true;
    bool locked = false;
    std::string activation = "enter"; // "enter", "action", "load"
    bool once = false;
    std::string flag;
    std::string text;
    std::string chara;
    std::string item;
    std::string targetMap;
    int targetPoint = 0;
    int roomIdx = 0;
    float targetPos[3] = {0.0f, 0.0f, 0.0f}; // door arrival point (editor space)
    bool hasTargetPos = false;
    std::string weatherKind = "rain"; // "none", "rain", "heavy_rain", "snow", "snow_rain"
    std::string group;                // outliner group name (empty: none)
    float slope[2] = {0.0f, 0.0f};    // floor ramp: height per metre along x and z
    int spawnState = -1;              // spawn AI entry state (-1 = chara table default)
};

struct EditorState {
    std::string currentMap = "map0_s00";
    std::string currentMod = "new_mod";
    bool unsaved = false;

    GizmoMode gizmo = GizmoMode::Select;
    PartMode part = PartMode::Object;
    ToolKind tool = ToolKind::None;

    bool snapGrid = true;
    bool snapGeo = true; // snap to vertices/corners of the map mesh and other objects
    float snapStep = 0.5f;
    bool showGrid = false;
    bool showGround = false;
    bool showWireframe = false;
    bool showModels = true;
    bool showCollision = false;
    bool showCameras = false;
    bool showBillboards = true;
    mutable GLuint leafTexId = 0;
    mutable bool leafTexSearched = false;
    mutable int leafTexW = 256, leafTexH = 256;
    mutable std::string leafTimName;
    bool showRooms = true;
    bool showWorldObjects = true;
    bool showSpawns = true;
    bool showDoors = true;
    bool showEvents = true;
    bool showMapPoints = true;
    std::string pendingLoadMap;
    int pendingLoadFrames = 0;
    // Pending switch waiting for the unsaved-changes question: 1 = map, 2 = mod.
    int pendingSwitchKind = 0;
    std::string pendingSwitchId;

    struct WorldInstance {
        std::string name;
        float pos[3] = {0, 0, 0};
        float origPos[3] = {0, 0, 0};
        float minB[3] = {0, 0, 0};
        float maxB[3] = {0, 0, 0};
        size_t vStart = 0, vEnd = 0;
        float radius = 1.0f;
        int cellX = 0, cellZ = 0;
        bool isGlobal = false;
    };
    std::vector<WorldInstance> worldInstances;
    int selectedWorldIdx = -1;

    struct MapEventInfo {
        int idx = 0;
        int poi = -1;
        std::string kind; // "door", "message", "fmv", "item", "event"
        std::string label;
        std::string flag;          // disabledEventFlag
        std::string reqFlag;       // requiredEventFlag
        std::string handler;       // MapEvent_* / func_* name from the eventParam comment
        std::string triggerType;   // TriggerType_* token
        std::string sysState;      // SysState_* token
        std::string targetMap;
        std::string requiredItem;  // InvItemId_* token
        std::string sfxPair;       // SfxPairIdx_* token
        int triggerKind = 0;       // 0 none, 1 AABB, 2 facing, 3 OBB facing, 4 OBB
        int activationType = 0;    // 0 none, 1 exclusive, 2 button, 3 item
        int flags8_13 = 0;         // e_EventDataUnkState bits
        int cameraRail = 0;        // field_8_24
        int param = 0;
        float x = 0.0f, y = 0.5f, z = 0.0f;
        bool hasPos = false;
    };
    std::vector<MapEventInfo> mapEvents;
    int selectedEventIdx = -1;

    struct MapSpawnPoint {
        std::string chara;
        std::string slotChara;
        int group = 0;
        int slot = 0;
        float x = 0.0f, z = 0.0f;
        float rotDeg = 0.0f;
        int entryState = 0;
        int difficultyMin = -1;
        std::string difficulty;
    };
    std::vector<MapSpawnPoint> mapSpawns;
    int selectedSpawnIdx = -1;

    struct MapPoint2d {
        int idx = 0;
        float x = 0.0f, z = 0.0f;
        int param0 = 0, param1 = 0;
        std::string paperMap;
        std::string loadingScreen;
    };
    std::vector<MapPoint2d> mapPoints;
    int selectedPointIdx = -1;

    struct DetectedRoom {
        std::string name; // e.g., "THR0006", "ER0000"
        float cx = 0.0f, cy = 0.0f, cz = 0.0f;
        int objCount = 0;
        int cellX = 0, cellZ = 0;
    };
    std::vector<DetectedRoom> detectedRooms;

    // Free camera
    float camPos[3] = {0.0f, 4.0f, 10.0f};
    float camYaw = 0.0f;
    float camPitch = -0.35f;
    float camSpeed = 8.0f;
    float camFov = 55.0f;
    int selectedVertIdx = -1;
    int selectedTriIdx = -1;
    std::vector<int> selectedFaces;            // multi-face selection (Face mode)
    std::vector<std::array<float, 3>> toolPoints; // points clicked so far by a multi-click tool
    bool groundProbe = false;

    // Console / automation (command line + output log).
    char consoleInput[256] = "";
    std::vector<std::string> consoleLog;

    // Optional second folder the saved files are copied to after each save.
    char syncToDir[256] = "";

    // MCP screenshot request: path to write on the next rendered frame.
    char screenshotPath[512] = "";

    // Scene objects & multi-select
    std::vector<EditorObject> objects;
    int selectedIdx = -1;
    std::vector<int> multiSelected;
    bool sceneGroupByKind = false;
    bool sceneNearest = false;
    int activeRoomFilter = -1; // -1 = all rooms
    char sceneFilter[128] = "";
    char modelsFilter[128] = "";
    char texFilter[64] = "";
    char mvFilter[128] = "";
    int mvTab = 0; // 0=All, 1=Characters/ANM, 2=Models/PLM
    std::string mvAssetName;
    float mvCenter[3] = {0, 0, 0};
    float mvRadius = 1.0f;
    std::vector<std::string> mvSubModels;
    int mvSelectedSubIdx = -1; // -1 = all sub-models combined
    float mvYaw = 0.5f;
    float mvPitch = 0.25f;
    bool mvLit = true;
    bool mvWire = false;
    bool mvSpin = true;
    bool mvIsChara = false;
    bool mvShowSkel = false;
    bool mvAnimPlaying = true;
    bool mvUseModelOrder = true;
    bool mvBoneFromName = true;
    float mvAnimFps = 15.0f;
    float mvAnimTime = 0.0f;
    int mvAnimKeyframeCount = 0;
    std::string mvCharaName;
    std::string mvCharaAnmPath;
    std::vector<u8> mvIlmData;
    std::vector<u8> mvAnmData;
    std::vector<std::string> mvCharaAnms;
    struct SkelLine { float x0, y0, z0, x1, y1, z1; };
    std::vector<SkelLine> mvSkelLines;
    UiRect mvRect;

    // Weather / Fog / Lighting (live viewport preview)
    bool weatherFog = false;
    float fogColor[3] = {0.42f, 0.44f, 0.46f};
    float fogStart = 8.0f;
    float fogEnd = 45.0f;
    float ambientLight = 1.0f;
    int weatherMode = 0; // 0=Clear, 1=Rain, 2=Snow, 3=Otherworld
    float weatherTime = 0.0f;

    // Camera zone PiP preview rect
    bool showCamPiP = true;
    UiRect camPiPRect;

    // 2D UV Editor
    bool showUvEditor = true;
    int uvDragCorner = -1;

    // Snap mode
    bool snapToVert = false;

    // Geometry snapping + 3D cursor.
    std::vector<std::array<float, 3>> snapCandidates;
    bool snapMarkerValid = false;
    float snapMarker[3] = {0.0f, 0.0f, 0.0f};
    bool hasCursor = false;
    float cursorPos[3] = {0.0f, 0.0f, 0.0f};
    bool mirrorAboutCursor = false;

    // Built-in Lua script editor
    char luaScriptBuf[16384] = "-- Custom story script (mods/<id>/scripts/main.lua)\nsh.log(\"Hello from \" .. sh.mod_id() .. \" on \" .. sh.map_name())\n";
    bool luaLoaded = false;
    std::string luaStatus = "Ready.";

    // Disc / IPD / LM info
    bool discReady = false;
    struct DiscAsset {
        std::string name;
        size_t sizeBytes = 0;
        int fileIdx = -1;
    };
    std::vector<DiscAsset> discAssets;
    DiscAsset mvCurrentAsset;

    struct MeshVert { float x, y, z; };
    struct MeshTri {
        u32 i0, i1, i2;
        float u0, v0, u1, v1, u2, v2;
        GLuint texId = 0;
    };
    std::vector<MeshVert> loadedMeshVerts;
    std::vector<MeshTri> loadedMeshTris;
    std::vector<MeshVert> mvVerts;
    std::vector<MeshTri> mvTris;
    // Rest-pose snapshot of the loaded chara (frame 0), drawn in-world for spawn
    // markers so the Model Viewer's animation playback doesn't animate the map.
    std::vector<MeshVert> mvRestVerts;
    std::vector<MeshTri> mvRestTris;
    std::string mvRestChara;
    std::string loadedMeshName;

    // Unified undo/redo: objects, world instance transforms and the mesh.
    struct UndoSnapshot {
        std::vector<EditorObject> objects;
        std::vector<WorldInstance> worldInstances;
        std::vector<MeshVert> meshVerts;
        std::vector<MeshTri> meshTris;
        std::string loadedMeshName;
    };
    std::vector<UndoSnapshot> undoStack;
    std::vector<UndoSnapshot> redoStack;

    // Editable mod meshes (mods/<mod>/meshes/<name>.mesh.json).
    struct ModMesh {
        std::string name;
        std::vector<MeshVert> verts;
        std::vector<MeshTri> tris;
    };
    std::vector<ModMesh> modMeshes;
    int openModMesh = -1; // -1 = the map's loaded geometry
    char newMeshNameBuf[64] = "new_mesh";

    // Parsed PLM/IPD geometry per placed model object, for in-world drawing.
    struct CachedMesh {
        std::vector<MeshVert> verts;
        std::vector<MeshTri> tris;
    };
    std::unordered_map<std::string, CachedMesh> modelMeshCache;
    std::unordered_map<std::string, bool> modelMeshTried;

    std::unordered_map<std::string, GLuint> texCache;
    std::unordered_map<GLuint, std::pair<int, int>> texSizeCache;
    std::unordered_map<std::string, int> timFileIdxByName;

    struct ColWall { float x0, y0, z0, x1, y1, z1; };
    struct ColFloor { float x, y, z, tiltX, tiltZ; };
    struct BillboardPt { float x, y, z; int type = 0; };
    struct CamZone {
        float swMinX, swMaxX, swMinZ, swMaxZ;
        float rdMinX, rdMaxX, rdMinZ, rdMaxZ;
        std::string camType;
    };
    std::vector<ColWall> colWalls;
    std::vector<ColFloor> colFloors;
    std::vector<BillboardPt> billboards;
    std::vector<CamZone> camZones;
    int selectedCamZone = -1;
    char newModIdBuf[64] = "my_story";
    char newModNameBuf[128] = "My Custom Story";

    // Interactive 3D gizmo drag state (-1 = none, 0 = X, 1 = Y, 2 = Z)
    int activeGizmoAxis = -1;
    float dragStartMouse[2] = {0.0f, 0.0f};
    float dragStartPos[3] = {0.0f, 0.0f, 0.0f};

    // Rectangle select, multi-object drag, clipboard, outliner rename.
    bool rectSelecting = false;
    float rectStart[2] = {0.0f, 0.0f};
    float rectEnd[2] = {0.0f, 0.0f};
    std::vector<int> dragIndices;
    std::vector<std::array<float, 3>> dragStartMulti;
    std::vector<EditorObject> clipboard;
    int renameIdx = -1;
    int renameFocus = 0;
    char renameBuf[128] = "";

    std::vector<std::vector<u8>> globalPlms;
    std::string loadedGlobalPrefix;

    GLuint previewTex = 0;
    int previewTexW = 0;
    int previewTexH = 0;
    std::string previewTexName;

    // Layout reset flag
    bool resetLayout = true;
    bool showHelp = false;
    char statusMsg[256] = "Ready. Right-click + WASD to fly, Left-click to select.";
};

void LoadMapAssetsFromDisc(EditorState& st) {
    st.discAssets.clear();
    Fs_InitFileTableForRegion((e_GameRegion)0);

    // Scan g_FileTable[0..FS_FILE_COUNT-1] for .LM / .IPD / .TIM / .ANM assets
    for (int i = 0; i < FS_FILE_COUNT; ++i) {
        const s_FileInfo& fi = g_FileTable[i];
        if (fi.blockCount == 0) continue;

        char name[9];
        u32 n0 = fi.name0123;
        u32 n1 = fi.name4567;
        for (int c = 0; c < 4; ++c) {
            name[c]     = (char)(0x20 + ((n0 >> (c * 6)) & 0x3F));
            name[c + 4] = (char)(0x20 + ((n1 >> (c * 6)) & 0x3F));
        }
        name[8] = '\0';
        // Trim trailing spaces
        for (int c = 7; c >= 0 && name[c] == ' '; --c) name[c] = '\0';

        const char* ext = g_FileExts[fi.type];
        if (!ext) continue;
        if (std::strcmp(ext, ".PLM") != 0 && std::strcmp(ext, ".IPD") != 0 &&
            std::strcmp(ext, ".TIM") != 0 && std::strcmp(ext, ".ANM") != 0 &&
            std::strcmp(ext, ".ILM") != 0) {
            continue;
        }

        const char* path = g_FilePaths[fi.pathIdx];
        std::string fullName = std::string(path ? path : "") + name + ext;
        st.discAssets.push_back({fullName, (size_t)fi.blockCount * 256, i});
        if (std::strcmp(ext, ".TIM") == 0) {
            st.timFileIdxByName[name] = i;
        }
    }

    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded %zu asset(s) from g_FileTable.",
                  st.discAssets.size());
}

bool ReadFileFromBin(int fileIdx, std::vector<u8>& out) {
    if (fileIdx < 0 || fileIdx >= FS_FILE_COUNT) return false;
    const s_FileInfo& fi = g_FileTable[fileIdx];
    size_t totalBytes = (size_t)fi.blockCount * 256;
    if (totalBytes == 0) return false;

    FILE* f = std::fopen("gamedata/Silent Hill (USA).bin", "rb");
    if (!f) {
        char* base = SDL_GetBasePath();
        if (base) {
            std::string p = std::string(base) + "gamedata/Silent Hill (USA).bin";
            f = std::fopen(p.c_str(), "rb");
            SDL_free(base);
        }
    }
    if (!f) return false;

    out.resize(totalBytes);
    size_t remaining = totalBytes;
    size_t offset = 0;
    u32 sector = fi.startSector;
    while (remaining > 0) {
        if (std::fseek(f, (long)sector * 2352L + 24L, SEEK_SET) != 0) break;
        size_t chunk = std::min<size_t>(2048, remaining);
        if (std::fread(out.data() + offset, 1, chunk, f) != chunk) break;
        offset += chunk;
        remaining -= chunk;
        sector++;
    }
    std::fclose(f);
    return remaining == 0;
}

void LoadTIMTextureFromDisc(EditorState& st, const EditorState::DiscAsset& asset, int clutRow = 0) {
    std::vector<u8> data;
    if (!ReadFileFromBin(asset.fileIdx, data) || data.size() < 20) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Failed to read %s from bin.", asset.name.c_str());
        return;
    }
    u32 magic = *(const u32*)(data.data());
    if (magic != 0x10) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Invalid TIM magic in %s.", asset.name.c_str());
        return;
    }
    u32 flags = *(const u32*)(data.data() + 4);
    int bppMode = flags & 0x3; // 0=4bpp, 1=8bpp, 2=16bpp
    bool hasClut = (flags & 0x8) != 0;

    size_t off = 8;
    std::vector<u16> clut;
    if (hasClut) {
        if (off + 12 > data.size()) return;
        u32 clutBytes = *(const u32*)(data.data() + off);
        size_t nColors = (clutBytes >= 12) ? (clutBytes - 12) / 2 : 0;
        clut.resize(nColors);
        if (off + 12 + nColors * 2 <= data.size()) {
            std::memcpy(clut.data(), data.data() + off + 12, nColors * 2);
        }
        off += clutBytes;
    }

    if (off + 12 > data.size()) return;
    u16 w16 = *(const u16*)(data.data() + off + 8);
    u16 h   = *(const u16*)(data.data() + off + 10);
    off += 12;

    int w = (bppMode == 0) ? w16 * 4 : (bppMode == 1 ? w16 * 2 : w16);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return;

    std::vector<u32> rgba((size_t)w * h, 0xFF000000u);
    auto rgb555to8888 = [](u16 c) -> u32 {
        u32 r = (c & 0x1F) << 3;
        u32 g = ((c >> 5) & 0x1F) << 3;
        u32 b = ((c >> 10) & 0x1F) << 3;
        u32 a = (c == 0) ? 0u : 255u;
        return (a << 24) | (b << 16) | (g << 8) | r;
    };

    int clutStride = (bppMode == 0) ? 16 : 256;
    size_t clutBase = (size_t)clutRow * (size_t)clutStride;
    if (clutBase >= clut.size()) clutBase = 0;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            u16 c = 0;
            if (bppMode == 0) {
                size_t idx = off + (size_t)y * (w / 2) + (x / 2);
                if (idx >= data.size()) break;
                u8 byte = data[idx];
                u8 ci = (x & 1) ? (byte >> 4) : (byte & 0xF);
                c = (clutBase + ci < clut.size()) ? clut[clutBase + ci] : 0;
            } else if (bppMode == 1) {
                size_t idx = off + (size_t)y * w + x;
                if (idx >= data.size()) break;
                u8 ci = data[idx];
                c = (clutBase + ci < clut.size()) ? clut[clutBase + ci] : 0;
            } else {
                size_t idx = off + ((size_t)y * w + x) * 2;
                if (idx + 1 >= data.size()) break;
                c = *(const u16*)(data.data() + idx);
            }
            rgba[(size_t)y * w + x] = rgb555to8888(c);
        }
    }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    st.previewTex = tex;
    st.previewTexW = w;
    st.previewTexH = h;
    st.previewTexName = asset.name;
    st.texSizeCache[tex] = {w, h};
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded TIM %s (%dx%d).", asset.name.c_str(), w, h);
}

GLuint GetOrLoadTIMByName(EditorState& st, const char* matName8, int clutRow = 0) {
    char clean[9];
    std::memcpy(clean, matName8, 8);
    clean[8] = '\0';
    for (int i = 7; i >= 0 && (clean[i] == ' ' || clean[i] == '\0'); --i) clean[i] = '\0';
    if (!clean[0]) return 0;

    std::string key = std::string(clean) + "#" + std::to_string(clutRow);
    auto it = st.texCache.find(key);
    if (it != st.texCache.end()) return it->second;

    auto fit = st.timFileIdxByName.find(clean);
    if (fit == st.timFileIdxByName.end()) {
        st.texCache[key] = 0;
        return 0;
    }

    EditorState::DiscAsset tmp;
    tmp.name = clean;
    tmp.fileIdx = fit->second;
    GLuint prev = st.previewTex;
    st.previewTex = 0;
    LoadTIMTextureFromDisc(st, tmp, clutRow);
    GLuint tex = st.previewTex;
    st.previewTex = prev;
    st.texCache[key] = tex;
    return tex;
}

void AppendLmGeometry(EditorState& st, const std::vector<u8>& data, size_t lmBase,
                      const float rot[9], const float trans[3],
                      std::vector<EditorState::MeshVert>& verts,
                      std::vector<EditorState::MeshTri>& tris,
                      const char* onlyModelName = nullptr) {
    if (lmBase + 20 > data.size()) return;
    u8 matCount = data[lmBase + 3];
    u32 matsOff = (u32)lmBase + *(const u32*)(data.data() + lmBase + 4);
    u8 lmModelCount = data[lmBase + 8];
    u32 lmModelsOff = (u32)lmBase + *(const u32*)(data.data() + lmBase + 12);

    for (u8 m = 0; m < lmModelCount; ++m) {
        size_t mOff = (size_t)lmModelsOff + (size_t)m * 16;
        if (mOff + 16 > data.size()) break;
        if (onlyModelName != nullptr) {
            char nm[9];
            std::memcpy(nm, data.data() + mOff, 8);
            nm[8] = '\0';
            for (int k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
            if (std::strcmp(onlyModelName, nm) != 0) continue;
        }
        u8 meshCount = data[mOff + 8];
        u32 meshesOff = (u32)lmBase + *(const u32*)(data.data() + mOff + 12);
        for (u8 k = 0; k < meshCount; ++k) {
            size_t kOff = (size_t)meshesOff + (size_t)k * 24;
            if (kOff + 24 > data.size()) break;
            u8 primCount = data[kOff + 0];
            u8 vertCount = data[kOff + 1];
            u32 primsOff   = (u32)lmBase + *(const u32*)(data.data() + kOff + 4);
            u32 vertsXyOff = (u32)lmBase + *(const u32*)(data.data() + kOff + 8);
            u32 vertsZOff  = (u32)lmBase + *(const u32*)(data.data() + kOff + 12);

            u32 baseVert = (u32)verts.size();
            for (u8 v = 0; v < vertCount; ++v) {
                size_t xyOff = (size_t)vertsXyOff + (size_t)v * 4;
                size_t zOff  = (size_t)vertsZOff  + (size_t)v * 2;
                if (xyOff + 4 > data.size() || zOff + 2 > data.size()) break;
                const s16* xy = (const s16*)(data.data() + xyOff);
                s16 z = *(const s16*)(data.data() + zOff);
                float lx = xy[0] / 256.0f;
                float ly = xy[1] / 256.0f;
                float lz = z / 256.0f;
                float wx = rot[0]*lx + rot[1]*ly + rot[2]*lz + trans[0];
                float wy = rot[3]*lx + rot[4]*ly + rot[5]*lz + trans[1];
                float wz = rot[6]*lx + rot[7]*ly + rot[8]*lz + trans[2];
                verts.push_back({wx, -wy, -wz});
            }

            for (u8 p = 0; p < primCount; ++p) {
                size_t pOff = (size_t)primsOff + (size_t)p * 20;
                if (pOff + 20 > data.size()) break;
                u8 v0 = data[pOff + 12];
                u8 v1 = data[pOff + 13];
                u8 v2 = data[pOff + 14];
                u8 v3 = data[pOff + 15];
                if (v0 >= vertCount || v1 >= vertCount || v2 >= vertCount) continue;
                u16 clutRaw = *(const u16*)(data.data() + pOff + 2);
                int clutRow = (clutRaw >> 6) & 0xFF;
                u16 field6 = *(const u16*)(data.data() + pOff + 6);
                int matIdx = (field6 >> 8) & 0x7F;
                if (matIdx >= 0x40) matIdx -= 0x80;
                GLuint tid = 0;
                if (matIdx >= 0 && matIdx < matCount) {
                    size_t mo = (size_t)matsOff + (size_t)matIdx * 24;
                    if (mo + 8 <= data.size()) {
                        // BG_ITEM.PLM materials TIM00/BG_ETC are bound at runtime with fixed
                        // image descriptors (func_8003BED0: clutY=0), so ignore the prim row.
                        if (std::strncmp((const char*)(data.data() + mo), "TIM00", 5) == 0 ||
                            std::strncmp((const char*)(data.data() + mo), "BG_ETC", 6) == 0)
                            clutRow = 0;
                        tid = GetOrLoadTIMByName(st, (const char*)(data.data() + mo), clutRow);
                    }
                }
                float tw = 256.0f, th = 256.0f;
                if (tid != 0) {
                    auto szIt = st.texSizeCache.find(tid);
                    if (szIt != st.texSizeCache.end()) {
                        tw = (float)szIt->second.first;
                        th = (float)szIt->second.second;
                    }
                }
                float u0 = data[pOff + 0] / tw, v0_uv = data[pOff + 1] / th;
                float u1 = data[pOff + 4] / tw, v1_uv = data[pOff + 5] / th;
                float u2 = data[pOff + 8] / tw, v2_uv = data[pOff + 9] / th;
                float u3 = data[pOff + 10] / tw, v3_uv = data[pOff + 11] / th;
                tris.push_back({baseVert + v0, baseVert + v1, baseVert + v2, u0, v0_uv, u1, v1_uv, u2, v2_uv, tid});
                if (v3 < vertCount && v3 != v2 && v3 != v0) {
                    tris.push_back({baseVert + v1, baseVert + v2, baseVert + v3, u1, v1_uv, u2, v2_uv, u3, v3_uv, tid});
                }
            }
        }
    }
}

bool LoadModMesh(EditorState& st, const std::string& name, EditorState::ModMesh& out); // defined with the mod mesh helpers

void EnsureModelMeshCached(EditorState& st, const std::string& assetName) {
    if (assetName.empty() || st.modelMeshTried.count(assetName)) return;
    st.modelMeshTried[assetName] = true;
    const float idRot[9] = {1,0,0, 0,1,0, 0,0,1};
    const float zeroT[3] = {0,0,0};

    // 0) Mod mesh (mods/<mod>/meshes/<name>.mesh.json) takes priority: fast and exact.
    {
        EditorState::ModMesh m;
        if (LoadModMesh(st, assetName, m) && !m.tris.empty()) {
            auto& cm = st.modelMeshCache[assetName];
            cm.verts = m.verts;
            cm.tris = m.tris;
            return;
        }
    }

    // 1) Exact asset path (e.g. "\BG\THR_GLB.PLM"): load the whole asset.
    for (const auto& a : st.discAssets) {
        if (a.name != assetName) continue;
        if (a.name.size() < 4) break;
        std::string ext = a.name.substr(a.name.size() - 4);
        if (ext != ".PLM" && ext != ".IPD") break;
        std::vector<u8> data;
        if (!ReadFileFromBin(a.fileIdx, data) || data.size() < 20) break;
        size_t lmBase = 0;
        if (data[0] == 0x14) {
            lmBase = *(const u32*)(data.data() + 4);
            if (lmBase + 20 > data.size()) break;
        }
        auto& cm = st.modelMeshCache[assetName];
        AppendLmGeometry(st, data, lmBase, idRot, zeroT, cm.verts, cm.tris);
        return;
    }

    // 2) A single model name (8-char name inside a PLM/IPD asset, the form the
    //    runtime resolves from the area's global PLM / loaded IPD chunks).
    //    Scan .PLM libraries first, then .IPD cells.
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& a : st.discAssets) {
            if (a.name.size() < 4) continue;
            std::string ext = a.name.substr(a.name.size() - 4);
            if (pass == 0 && ext != ".PLM") continue;
            if (pass == 1 && ext != ".IPD") continue;
            std::vector<u8> data;
            if (!ReadFileFromBin(a.fileIdx, data) || data.size() < 20) continue;
            size_t lmBase = 0;
            if (data[0] == 0x14) {
                lmBase = *(const u32*)(data.data() + 4);
                if (lmBase + 20 > data.size()) continue;
            }
            if (lmBase + 20 > data.size()) continue;
            u8 mc = data[lmBase + 8];
            u32 mOffBase = (u32)lmBase + *(const u32*)(data.data() + lmBase + 12);
            bool hasModel = false;
            for (u8 m = 0; m < mc; ++m) {
                size_t mo = (size_t)mOffBase + (size_t)m * 16;
                if (mo + 8 > data.size()) break;
                char nm[9];
                std::memcpy(nm, data.data() + mo, 8);
                nm[8] = '\0';
                for (int k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
                if (assetName == nm) { hasModel = true; break; }
            }
            if (!hasModel) continue;
            auto& cm = st.modelMeshCache[assetName];
            AppendLmGeometry(st, data, lmBase, idRot, zeroT, cm.verts, cm.tris, assetName.c_str());
            return;
        }
    }

    // 3) A mod mesh of the mod (mods/<mod>/meshes/<name>.mesh.json).
    {
        EditorState::ModMesh m;
        if (LoadModMesh(st, assetName, m)) {
            auto& cm = st.modelMeshCache[assetName];
            cm.verts = m.verts;
            cm.tris = m.tris;
        }
    }
}

bool EnsureLeafTexture(EditorState& st) {
    // Gfx_BillboardDraw (bodyprog_80055028.c) draws tree/branch billboards with
    // tpage 0x2C (4bpp page at VRAM x=768,y=0), clut 0x8C (clutX=192, clutY=2 ->
    // CLUT row 2) and UV 0..63 x 128..191. On the US disc that band lives in
    // TIM/BG_ETC.TIM (128x256, uploaded at VRAM (768,0) by GameFs_BgEtcGfxLoad),
    // so resolve it by name first.
    {
        GLuint tid = GetOrLoadTIMByName(st, "BG_ETC", (0x8C >> 6) & 0x1F);
        if (tid != 0) {
            st.leafTexId = tid;
            st.leafTimName = "\\TIM\\BG_ETC.TIM";
            auto szIt = st.texSizeCache.find(tid);
            if (szIt != st.texSizeCache.end()) {
                st.leafTexW = szIt->second.first;
                st.leafTexH = szIt->second.second;
            }
            return true;
        }
    }
    // Fallback: scan TIM headers for an image occupying VRAM 768..831 x 128..191.
    auto tryFindLeaf = [&](bool bgOnly) -> bool {
        for (const auto& a : st.discAssets) {
            if (bgOnly && a.name.rfind("\\BG\\", 0) != 0) continue;
            if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
            std::vector<u8> raw;
            if (!ReadFileFromBin(a.fileIdx, raw) || raw.size() < 32) continue;
            if (*(const u32*)(raw.data()) != 0x10) continue;
            u32 flags = *(const u32*)(raw.data() + 4);
            int bpp = (int)(flags & 3);
            bool hasClut = (flags & 0x8) != 0;
            size_t off = 8;
            if (hasClut) {
                if (off + 12 > raw.size()) continue;
                off += *(const u32*)(raw.data() + off);
            }
            if (off + 12 > raw.size()) continue;
            u16 dx = *(const u16*)(raw.data() + off + 4);
            u16 dy = *(const u16*)(raw.data() + off + 6);
            u16 w16 = *(const u16*)(raw.data() + off + 8);
            u16 h = *(const u16*)(raw.data() + off + 10);
            int wpx = (bpp == 0) ? (int)w16 * 4 : (bpp == 1 ? (int)w16 * 2 : (int)w16);
            if (dx < 832 && dx + wpx > 768 && dy < 192 && dy + h > 128) {
                std::string shortNm = a.name.substr(4, a.name.size() - 8);
                GLuint tid = GetOrLoadTIMByName(st, shortNm.c_str(), (0x8C >> 6) & 0x1F);
                if (tid != 0) {
                    st.leafTexId = tid;
                    st.leafTimName = a.name;
                    auto szIt = st.texSizeCache.find(tid);
                    if (szIt != st.texSizeCache.end()) {
                        st.leafTexW = szIt->second.first;
                        st.leafTexH = szIt->second.second;
                    }
                    return true;
                }
            }
        }
        return false;
    };
    return tryFindLeaf(true) || tryFindLeaf(false);
}

// Gfx_BillboardDraw (bodyprog_80055028.c) draws tree/branch billboards as clusters
// of camera-facing diamond sprites sampled from BG_ETC.TIM (tpage 0x2C, clut 0x8C,
// UV 0..63 x 128..191). Layouts are D_800AE204[0..11] (tree, 12 sprites) and
// D_800AE204[12..16] (branch, 5 sprites): offset radius/angle/height and sprite
// half-sizes are in Q8 world units (256 = 1 m). Sprite quad (setXY4): bottom =
// anchor (0,128), right (63,128), left (0,191), top (63,191).
struct LeafSprite { s16 posY; s16 radius; s16 angle; s16 halfW; s16 halfH; };
static const LeafSprite kLeafTreeSprites[12] = {
    {   89, 102, 1820, 542, 387 },
    {   21, 306, 3413, 573, 356 },
    {    4, 306,  682, 558, 356 },
    {  -30, 289, 2275, 527, 418 },
    {  -64, 255, 3072, 527, 465 },
    { -115, 306,  341, 449, 387 },
    { -200, 289, 1137, 589, 465 },
    { -285, 221, 2048, 496, 387 },
    { -370, 272, 2844, 465, 387 },
    { -455, 255, 3413, 449, 387 },
    { -642, 170,    0, 418, 310 },
    { -727, 136,  910, 387, 310 },
};
static const LeafSprite kLeafBranchSprites[5] = {
    {   13,  30, 2503, 270, 270 },
    {  -64,  60,  568, 360, 240 },
    { -115, 100, 2048, 340, 190 },
    { -141,  30, 1137, 270, 240 },
    { -192,  70, 3640, 340, 180 },
};

void DrawLeafBillboards(const EditorState& st) {
    if (!st.showBillboards || st.billboards.empty()) return;
    if (!st.leafTexSearched) {
        st.leafTexSearched = true;
        EnsureLeafTexture(const_cast<EditorState&>(st));
    }
    if (st.leafTexId == 0) return;
    float u0 = 0.0f / (float)st.leafTexW;
    float u1 = 63.0f / (float)st.leafTexW;
    float v0 = 128.0f / (float)st.leafTexH;
    float v1 = 191.0f / (float)st.leafTexH;
    float rightX = std::cos(st.camYaw);
    float rightZ = -std::sin(st.camYaw);
    float upX = std::sin(st.camPitch) * std::sin(st.camYaw);
    float upY = std::cos(st.camPitch);
    float upZ = std::sin(st.camPitch) * std::cos(st.camYaw);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.15f);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, st.leafTexId);
    glColor3f(1.0f, 1.0f, 1.0f);
    glBegin(GL_QUADS);
    for (const auto& bp : st.billboards) {
        const LeafSprite* sprites = (bp.type == 1) ? kLeafBranchSprites : kLeafTreeSprites;
        int count = (bp.type == 1) ? 5 : 12;
        for (int c = 0; c < count; ++c) {
            const LeafSprite& sp = sprites[c];
            float ang = sp.angle * (2.0f * 3.14159265f / 4096.0f);
            float wx = bp.x + (sp.radius * std::sin(ang)) / 256.0f;
            float wy = bp.y - sp.posY / 256.0f;
            float wz = bp.z - (sp.radius * std::cos(ang)) / 256.0f;
            float hw = sp.halfW / 256.0f;
            float hh = sp.halfH / 256.0f;
            glTexCoord2f(u0, v0); glVertex3f(wx, wy, wz);
            glTexCoord2f(u1, v0); glVertex3f(wx + rightX * hw + upX * hh, wy + upY * hh, wz + rightZ * hw + upZ * hh);
            glTexCoord2f(u1, v1); glVertex3f(wx + upX * 2.0f * hh, wy + upY * 2.0f * hh, wz + upZ * 2.0f * hh);
            glTexCoord2f(u0, v1); glVertex3f(wx - rightX * hw + upX * hh, wy + upY * hh, wz - rightZ * hw + upZ * hh);
        }
    }
    glEnd();
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_ALPHA_TEST);
}

EditorState::UndoSnapshot MakeUndoSnapshot(const EditorState& st) {
    EditorState::UndoSnapshot snap;
    snap.objects = st.objects;
    snap.worldInstances = st.worldInstances;
    snap.meshVerts = st.loadedMeshVerts;
    snap.meshTris = st.loadedMeshTris;
    snap.loadedMeshName = st.loadedMeshName;
    return snap;
}

void ApplyUndoSnapshot(EditorState& st, EditorState::UndoSnapshot&& snap) {
    st.objects = std::move(snap.objects);
    st.worldInstances = std::move(snap.worldInstances);
    st.loadedMeshVerts = std::move(snap.meshVerts);
    st.loadedMeshTris = std::move(snap.meshTris);
    st.loadedMeshName = std::move(snap.loadedMeshName);
}

void PushUndo(EditorState& st) {
    st.undoStack.push_back(MakeUndoSnapshot(st));
    if (st.undoStack.size() > 64) st.undoStack.erase(st.undoStack.begin());
    st.redoStack.clear();
}

void DoUndo(EditorState& st) {
    if (st.undoStack.empty()) return;
    st.redoStack.push_back(MakeUndoSnapshot(st));
    ApplyUndoSnapshot(st, std::move(st.undoStack.back()));
    st.undoStack.pop_back();
    if (st.selectedIdx >= (int)st.objects.size()) st.selectedIdx = (int)st.objects.size() - 1;
    if (st.selectedWorldIdx >= (int)st.worldInstances.size()) st.selectedWorldIdx = (int)st.worldInstances.size() - 1;
    st.unsaved = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Undo (%zu left).", st.undoStack.size());
}

void DoRedo(EditorState& st) {
    if (st.redoStack.empty()) return;
    st.undoStack.push_back(MakeUndoSnapshot(st));
    ApplyUndoSnapshot(st, std::move(st.redoStack.back()));
    st.redoStack.pop_back();
    if (st.selectedIdx >= (int)st.objects.size()) st.selectedIdx = (int)st.objects.size() - 1;
    if (st.selectedWorldIdx >= (int)st.worldInstances.size()) st.selectedWorldIdx = (int)st.worldInstances.size() - 1;
    st.unsaved = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Redo (%zu left).", st.redoStack.size());
}

std::vector<int> SelectedObjectIndices(const EditorState& st) {
    std::vector<int> idx;
    if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) idx.push_back(st.selectedIdx);
    for (int i : st.multiSelected) {
        if (i >= 0 && i < (int)st.objects.size() && std::find(idx.begin(), idx.end(), i) == idx.end())
            idx.push_back(i);
    }
    return idx;
}

bool RaycastDownToMesh(const EditorState& st, float x, float z, float fromY, float& outY) {
    bool found = false;
    float bestY = -1e9f;
    for (const auto& t : st.loadedMeshTris) {
        const auto& a = st.loadedMeshVerts[t.i0];
        const auto& b = st.loadedMeshVerts[t.i1];
        const auto& c = st.loadedMeshVerts[t.i2];
        float denom = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::fabs(denom) < 1e-9f) continue;
        float w0 = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / denom;
        float w1 = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / denom;
        float w2 = 1.0f - w0 - w1;
        if (w0 < -0.001f || w1 < -0.001f || w2 < -0.001f) continue;
        float y = w0 * a.y + w1 * b.y + w2 * c.y;
        if (y <= fromY + 0.05f && y > bestY) { bestY = y; found = true; }
    }
    if (found) outY = bestY;
    return found;
}

void DropSelectedToFloor(EditorState& st) {
    std::vector<int> idx = SelectedObjectIndices(st);
    if (idx.empty()) return;
    PushUndo(st);
    int moved = 0;
    for (int i : idx) {
        auto& o = st.objects[i];
        float fy;
        if (RaycastDownToMesh(st, o.pos[0], o.pos[2], o.pos[1] + 0.05f, fy)) {
            o.pos[1] = fy;
            moved++;
        }
    }
    st.unsaved = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Dropped %d object(s) to the floor", moved);
}

void CopySelected(EditorState& st, bool cut) {
    std::vector<int> idx = SelectedObjectIndices(st);
    if (idx.empty()) return;
    st.clipboard.clear();
    for (int i : idx) st.clipboard.push_back(st.objects[i]);
    if (cut) {
        PushUndo(st);
        std::sort(idx.begin(), idx.end(), std::greater<int>());
        for (int i : idx) {
            if (i >= 0 && i < (int)st.objects.size()) st.objects.erase(st.objects.begin() + i);
        }
        st.selectedIdx = -1;
        st.multiSelected.clear();
        st.unsaved = true;
    }
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "%s %zu object(s)", cut ? "Cut" : "Copied", st.clipboard.size());
}

void PasteClipboard(EditorState& st) {
    if (st.clipboard.empty()) return;
    PushUndo(st);
    st.multiSelected.clear();
    int n = (int)st.clipboard.size();
    for (int k = 0; k < n; ++k) {
        EditorObject o = st.clipboard[k];
        o.id += "_copy";
        float baseX = st.hasCursor ? st.cursorPos[0] : st.camPos[0];
        float baseY = st.hasCursor ? st.cursorPos[1] : 0.0f;
        float baseZ = st.hasCursor ? st.cursorPos[2] : st.camPos[2];
        o.pos[0] = baseX + (k - (n - 1) * 0.5f) * 1.0f;
        o.pos[1] = baseY;
        o.pos[2] = baseZ;
        st.objects.push_back(o);
        st.multiSelected.push_back((int)st.objects.size() - 1);
    }
    st.selectedIdx = (int)st.objects.size() - 1;
    st.unsaved = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Pasted %d object(s) %s", n,
                  st.hasCursor ? "at the 3D cursor" : "at the camera");
}

bool ProjectWorldToScreen(const EditorState& st, float wx, float wy, float wz, int winW, int winH, float& sx, float& sy);

void ScreenRay(const EditorState& st, float mouseX, float mouseY, int winW, int winH, float origin[3], float dir[3]) {
    float ndcX = (2.0f * mouseX) / (float)winW - 1.0f;
    float ndcY = 1.0f - (2.0f * mouseY) / (float)winH;
    float aspect = (float)winW / (float)winH;
    float tanHalfFov = std::tan(st.camFov * 3.14159265f / 360.0f);
    float rx = ndcX * aspect * tanHalfFov;
    float ry = ndcY * tanHalfFov;
    float rz = -1.0f;
    float cp = std::cos(st.camPitch), sp = std::sin(st.camPitch);
    float cy = std::cos(st.camYaw), sy = std::sin(st.camYaw);
    float ry1 = ry * cp - rz * sp;
    float rz1 = ry * sp + rz * cp;
    dir[0] = rx * cy + rz1 * sy;
    dir[1] = ry1;
    dir[2] = -rx * sy + rz1 * cy;
    float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (len > 1e-6f) { dir[0] /= len; dir[1] /= len; dir[2] /= len; }
    origin[0] = st.camPos[0];
    origin[1] = st.camPos[1];
    origin[2] = st.camPos[2];
}

bool FindSnapCandidate(const EditorState& st, float mouseX, float mouseY, int winW, int winH, float out[3]) {
    if (st.snapCandidates.empty()) return false;
    float bestD = 16.0f;
    bool found = false;
    for (const auto& c : st.snapCandidates) {
        float sx, sy;
        if (!ProjectWorldToScreen(st, c[0], c[1], c[2], winW, winH, sx, sy)) continue;
        float d = std::hypot(mouseX - sx, mouseY - sy);
        if (d < bestD) { bestD = d; out[0] = c[0]; out[1] = c[1]; out[2] = c[2]; found = true; }
    }
    return found;
}

void AlignSelected(EditorState& st, int axis, int mode) {
    std::vector<int> idx = SelectedObjectIndices(st);
    if (idx.size() < 2) return;
    int ref = (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) ? st.selectedIdx : idx.back();
    auto extent = [&](const EditorObject& o, float& lo, float& hi) {
        if (axis == 1) { lo = o.pos[1]; hi = o.pos[1] + o.scale[1]; }
        else if (axis == 0) { lo = o.pos[0] - 0.5f * o.scale[0]; hi = o.pos[0] + 0.5f * o.scale[0]; }
        else { lo = o.pos[2] - 0.5f * o.scale[2]; hi = o.pos[2] + 0.5f * o.scale[2]; }
    };
    float rlo, rhi;
    extent(st.objects[ref], rlo, rhi);
    float rval = (mode == 0) ? rlo : (mode == 1 ? (rlo + rhi) * 0.5f : rhi);
    PushUndo(st);
    for (int i : idx) {
        if (i == ref) continue;
        float lo, hi;
        extent(st.objects[i], lo, hi);
        float cur = (mode == 0) ? lo : (mode == 1 ? (lo + hi) * 0.5f : hi);
        st.objects[i].pos[axis] += (rval - cur);
    }
    st.unsaved = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Aligned %zu object(s) on %c", idx.size(), "XYZ"[axis]);
}

std::vector<int> SelectedFaceIndices(const EditorState& st) {
    std::vector<int> out;
    for (int fi : st.selectedFaces) {
        if (fi >= 0 && fi < (int)st.loadedMeshTris.size() && std::find(out.begin(), out.end(), fi) == out.end())
            out.push_back(fi);
    }
    if (out.empty() && st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size())
        out.push_back(st.selectedTriIdx);
    return out;
}

// Clicks on the ground plane (y = 0) for the collision tools.
bool MouseToGround(const EditorState& st, float mx, float my, int winW, int winH, float out[3]) {
    float ro[3], rd[3];
    ScreenRay(st, mx, my, winW, winH, ro, rd);
    if (std::fabs(rd[1]) < 1e-5f) return false;
    float t = -ro[1] / rd[1];
    if (t <= 0.0f) return false;
    out[0] = ro[0] + rd[0] * t;
    out[1] = 0.0f;
    out[2] = ro[2] + rd[2] * t;
    return true;
}

int CollisionFromFaces(EditorState& st, bool allFaces) {
    std::vector<int> faces;
    if (allFaces) {
        faces.resize(st.loadedMeshTris.size());
        for (int i = 0; i < (int)faces.size(); ++i) faces[i] = i;
    } else {
        faces = SelectedFaceIndices(st);
    }
    if (faces.empty()) return 0;
    PushUndo(st);
    int created = 0;
    for (int fi : faces) {
        if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
        const auto& t = st.loadedMeshTris[fi];
        const auto& a = st.loadedMeshVerts[t.i0];
        const auto& b = st.loadedMeshVerts[t.i1];
        const auto& c = st.loadedMeshVerts[t.i2];
        float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
        float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        float nx = uy * vz - uz * vy;
        float ny = uz * vx - ux * vz;
        float nz = ux * vy - uy * vx;
        float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nl < 1e-6f) continue;
        nx /= nl;
        ny /= nl;
        nz /= nl;
        float minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
        float minZ = std::min({a.z, b.z, c.z}), maxZ = std::max({a.z, b.z, c.z});
        float minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
        EditorObject o;
        if (std::fabs(ny) > 0.7f) {
            o.id = "floor_" + std::to_string(st.objects.size() + 1);
            o.kind = "floor";
            o.pos[0] = (minX + maxX) * 0.5f;
            o.pos[1] = minY - 0.1f;
            o.pos[2] = (minZ + maxZ) * 0.5f;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = 0.1f;
            o.scale[2] = std::max(0.2f, maxZ - minZ);
        } else if (std::fabs(ny) > 0.2f) {
            // Sloped face: a ramp floor. Plane y = cy - (nx/ny)(x-cx) - (nz/ny)(z-cz).
            float cx = (a.x + b.x + c.x) / 3.0f;
            float cy = (a.y + b.y + c.y) / 3.0f;
            float cz = (a.z + b.z + c.z) / 3.0f;
            o.id = "ramp_" + std::to_string(st.objects.size() + 1);
            o.kind = "floor";
            o.pos[0] = cx;
            o.pos[1] = cy - 0.1f;
            o.pos[2] = cz;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = 0.1f;
            o.scale[2] = std::max(0.2f, maxZ - minZ);
            o.slope[0] = -nx / ny;
            o.slope[1] = -nz / ny;
        } else {
            o.id = "wall_" + std::to_string(st.objects.size() + 1);
            o.kind = "wall";
            o.pos[0] = (minX + maxX) * 0.5f;
            o.pos[1] = minY;
            o.pos[2] = (minZ + maxZ) * 0.5f;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = std::max(0.2f, maxY - minY);
            o.scale[2] = std::max(0.2f, maxZ - minZ);
        }
        st.objects.push_back(o);
        created++;
    }
    st.unsaved = true;
    return created;
}

// --- Editable mod meshes (mods/<mod>/meshes/<name>.mesh.json) ---

std::string JsonEscape(const std::string& s); // defined with the object saver below

std::string TexKeyForId(const EditorState& st, GLuint id) {
    if (id == 0) return "";
    for (const auto& kv : st.texCache) {
        if (kv.second == id) return kv.first;
    }
    if (id == st.previewTex && !st.previewTexName.empty()) {
        // The preview texture came from the Models list: "\BG\NAME.TIM" -> "NAME#0".
        std::string base = st.previewTexName;
        size_t slash = base.find_last_of("\\/");
        if (slash != std::string::npos) base = base.substr(slash + 1);
        size_t dot = base.find_last_of('.');
        if (dot != std::string::npos) base = base.substr(0, dot);
        return base + "#0";
    }
    return "";
}

GLuint LoadTexFromKey(EditorState& st, const std::string& key) {
    if (key.empty()) return 0;
    size_t hash = key.find('#');
    if (hash == std::string::npos) return GetOrLoadTIMByName(st, key.c_str(), 0);
    std::string name = key.substr(0, hash);
    int row = std::atoi(key.c_str() + hash + 1);
    return GetOrLoadTIMByName(st, name.c_str(), row);
}

// Copies a saved file to the optional second folder (mod's working copy) keeping its path.
void SyncCopyFile(const EditorState& st, const fs::path& relPath, const fs::path& file) {
    if (st.syncToDir[0] == '\0') return;
    std::error_code ec;
    fs::path dst = fs::path(st.syncToDir) / relPath;
    fs::create_directories(dst.parent_path(), ec);
    fs::copy_file(file, dst, fs::copy_options::overwrite_existing, ec);
}

bool SaveModMesh(EditorState& st, const EditorState::ModMesh& m) {
    std::error_code ec;
    fs::path dir = fs::path("mods") / st.currentMod / "meshes";
    fs::create_directories(dir, ec);
    fs::path file = dir / (m.name + ".mesh.json");
    FILE* f = std::fopen(file.string().c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "{\n  \"format\": \"sh-editor-mesh\",\n  \"version\": 1,\n  \"name\": \"%s\",\n  \"verts\": [\n", JsonEscape(m.name).c_str());
    for (size_t i = 0; i < m.verts.size(); ++i) {
        std::fprintf(f, "    [%.4f, %.4f, %.4f]%s\n", m.verts[i].x, m.verts[i].y, m.verts[i].z,
                     (i + 1 < m.verts.size()) ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"tris\": [\n");
    for (size_t i = 0; i < m.tris.size(); ++i) {
        const auto& t = m.tris[i];
        std::string tex = TexKeyForId(st, t.texId);
        std::fprintf(f, "    {\"i0\": %u, \"i1\": %u, \"i2\": %u, \"uv\": [%.4f, %.4f, %.4f, %.4f, %.4f, %.4f], \"tex\": \"%s\"}%s\n",
                     t.i0, t.i1, t.i2, t.u0, t.v0, t.u1, t.v1, t.u2, t.v2, JsonEscape(tex).c_str(),
                     (i + 1 < m.tris.size()) ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
    std::fclose(f);
    SyncCopyFile(st, fs::path("meshes") / (m.name + ".mesh.json"), file);
    return true;
}

bool LoadModMesh(EditorState& st, const std::string& name, EditorState::ModMesh& out) {
    fs::path file = fs::path("mods") / st.currentMod / "meshes" / (name + ".mesh.json");
    FILE* f = std::fopen(file.string().c_str(), "rb");
    if (!f) return false;
    out.name = name;
    out.verts.clear();
    out.tris.clear();
    char line[1024];
    bool inTris = false;
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strstr(line, "\"tris\"")) { inTris = true; continue; }
        if (inTris) {
            const char* i0p = std::strstr(line, "\"i0\": ");
            if (!i0p) continue;
            unsigned i0 = 0, i1 = 0, i2 = 0;
            float uv[6] = {0, 0, 0, 0, 0, 0};
            std::sscanf(i0p, "\"i0\": %u, \"i1\": %u, \"i2\": %u, \"uv\": [%f, %f, %f, %f, %f, %f]",
                        &i0, &i1, &i2, &uv[0], &uv[1], &uv[2], &uv[3], &uv[4], &uv[5]);
            EditorState::MeshTri t{};
            t.i0 = i0; t.i1 = i1; t.i2 = i2;
            t.u0 = uv[0]; t.v0 = uv[1];
            t.u1 = uv[2]; t.v1 = uv[3];
            t.u2 = uv[4]; t.v2 = uv[5];
            std::string tex;
            const char* tp = std::strstr(line, "\"tex\": \"");
            if (tp) {
                tp += 8;
                const char* te = std::strchr(tp, '"');
                if (te) tex.assign(tp, (size_t)(te - tp));
            }
            t.texId = LoadTexFromKey(st, tex);
            out.tris.push_back(t);
        } else {
            const char* p = std::strchr(line, '[');
            if (!p) continue;
            float x = 0, y = 0, z = 0;
            if (std::sscanf(p, "[%f, %f, %f]", &x, &y, &z) == 3)
                out.verts.push_back({x, y, z});
        }
    }
    std::fclose(f);
    return true;
}

void ScanModMeshes(EditorState& st) {
    st.modMeshes.clear();
    fs::path dir = fs::path("mods") / st.currentMod / "meshes";
    std::error_code ec;
    if (!fs::exists(dir, ec)) return;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string fn = e.path().filename().string();
        if (fn.size() > 11 && fn.substr(fn.size() - 11) == ".mesh.json") {
            EditorState::ModMesh m;
            m.name = fn.substr(0, fn.size() - 11);
            st.modMeshes.push_back(m);
        }
    }
    std::sort(st.modMeshes.begin(), st.modMeshes.end(), [](const EditorState::ModMesh& a, const EditorState::ModMesh& b) {
        return a.name < b.name;
    });
}

bool OpenModMesh(EditorState& st, int index) {
    if (index < 0 || index >= (int)st.modMeshes.size()) {
        st.openModMesh = -1;
        return false;
    }
    EditorState::ModMesh m;
    if (!LoadModMesh(st, st.modMeshes[index].name, m)) return false;
    st.modMeshes[index] = m;
    st.loadedMeshVerts = m.verts;
    st.loadedMeshTris = m.tris;
    st.loadedMeshName = m.name;
    st.openModMesh = index;
    return true;
}

bool SaveOpenModMesh(EditorState& st) {
    if (st.openModMesh < 0 || st.openModMesh >= (int)st.modMeshes.size()) return false;
    EditorState::ModMesh& m = st.modMeshes[st.openModMesh];
    m.verts = st.loadedMeshVerts;
    m.tris = st.loadedMeshTris;
    return SaveModMesh(st, m);
}

// --- TIM export/import (TGA round-trip into a loose TIM override) ---

struct TimInfo {
    int bppMode = 0; // 0=4bpp, 1=8bpp, 2=16bpp
    int w = 0, h = 0;
    bool hasClut = false;
    size_t clutRowStride = 16;
    size_t imageOffset = 0;
    std::vector<u16> clut;
    std::vector<u8> raw;
};

bool ParseTim(const std::vector<u8>& raw, TimInfo& t) {
    if (raw.size() < 20 || *(const u32*)raw.data() != 0x10) return false;
    t.raw = raw;
    u32 flags = *(const u32*)(raw.data() + 4);
    t.bppMode = (int)(flags & 3);
    t.hasClut = (flags & 8) != 0;
    size_t off = 8;
    if (t.hasClut) {
        if (off + 12 > raw.size()) return false;
        u32 clutBytes = *(const u32*)(raw.data() + off);
        if (clutBytes < 12 || off + clutBytes > raw.size()) return false;
        size_t nColors = (clutBytes - 12) / 2;
        t.clut.resize(nColors);
        if (off + 12 + nColors * 2 <= raw.size())
            std::memcpy(t.clut.data(), raw.data() + off + 12, nColors * 2);
        t.clutRowStride = (t.bppMode == 0) ? 16 : 256;
        off += clutBytes;
    }
    if (off + 12 > raw.size()) return false;
    u16 w16 = *(const u16*)(raw.data() + off + 8);
    u16 h = *(const u16*)(raw.data() + off + 10);
    t.w = (t.bppMode == 0) ? (int)w16 * 4 : (t.bppMode == 1 ? (int)w16 * 2 : (int)w16);
    t.h = (int)h;
    if (t.w <= 0 || t.h <= 0 || t.w > 1024 || t.h > 1024) return false;
    t.imageOffset = off + 12;
    size_t need = (t.bppMode == 0) ? ((size_t)t.h * (size_t)(t.w / 2))
                 : (t.bppMode == 1 ? ((size_t)t.h * (size_t)t.w) : ((size_t)t.h * (size_t)t.w * 2));
    if (t.imageOffset + need > raw.size()) return false;
    return true;
}

u32 Rgb555ToRgba(u16 c) {
    u32 r = (u32)((c & 0x1F) << 3);
    u32 g = (u32)(((c >> 5) & 0x1F) << 3);
    u32 b = (u32)(((c >> 10) & 0x1F) << 3);
    u32 a = (c == 0) ? 0u : 255u;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

void TimDecodeRGBA(const TimInfo& t, int clutRow, std::vector<u32>& outRGBA) {
    outRGBA.assign((size_t)t.w * (size_t)t.h, 0xFF000000u);
    size_t clutBase = (size_t)clutRow * t.clutRowStride;
    if (clutBase >= t.clut.size()) clutBase = 0;
    const u8* px = t.raw.data() + t.imageOffset;
    for (int y = 0; y < t.h; ++y) {
        for (int x = 0; x < t.w; ++x) {
            u16 c = 0;
            if (t.bppMode == 0) {
                u8 byte = px[(size_t)y * (size_t)(t.w / 2) + (size_t)(x / 2)];
                u8 ci = (x & 1) ? (u8)(byte >> 4) : (u8)(byte & 0xF);
                c = (clutBase + ci < t.clut.size()) ? t.clut[clutBase + ci] : 0;
            } else if (t.bppMode == 1) {
                u8 ci = px[(size_t)y * (size_t)t.w + (size_t)x];
                c = (clutBase + ci < t.clut.size()) ? t.clut[clutBase + ci] : 0;
            } else {
                c = *(const u16*)(px + ((size_t)y * (size_t)t.w + (size_t)x) * 2);
            }
            outRGBA[(size_t)y * (size_t)t.w + (size_t)x] = Rgb555ToRgba(c);
        }
    }
}

bool WriteTgaRGBA(const std::string& path, int w, int h, const std::vector<u32>& rgba) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    u8 hdr[18] = {0};
    hdr[2] = 2;
    hdr[12] = (u8)(w & 0xFF); hdr[13] = (u8)((w >> 8) & 0xFF);
    hdr[14] = (u8)(h & 0xFF); hdr[15] = (u8)((h >> 8) & 0xFF);
    hdr[16] = 32;
    hdr[17] = 0x28;
    std::fwrite(hdr, 1, 18, f);
    for (int i = 0; i < w * h; ++i) {
        u32 c = rgba[(size_t)i];
        u8 bgra[4] = { (u8)(c & 0xFF), (u8)((c >> 8) & 0xFF), (u8)((c >> 16) & 0xFF), (u8)((c >> 24) & 0xFF) };
        std::fwrite(bgra, 1, 4, f);
    }
    std::fclose(f);
    return true;
}

bool ReadTgaRGBA(const std::string& path, int& w, int& h, std::vector<u32>& rgba) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    u8 hdr[18];
    if (std::fread(hdr, 1, 18, f) != 18 || hdr[2] != 2) { std::fclose(f); return false; }
    w = hdr[12] | (hdr[13] << 8);
    h = hdr[14] | (hdr[15] << 8);
    int bpp = hdr[16];
    bool topLeft = (hdr[17] & 0x20) != 0;
    if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32)) { std::fclose(f); return false; }
    int bytes = bpp / 8;
    std::vector<u8> data((size_t)w * (size_t)h * (size_t)bytes);
    if (std::fread(data.data(), 1, data.size(), f) != data.size()) { std::fclose(f); return false; }
    std::fclose(f);
    rgba.resize((size_t)w * (size_t)h);
    for (int y = 0; y < h; ++y) {
        int sy = topLeft ? y : (h - 1 - y);
        for (int x = 0; x < w; ++x) {
            const u8* p = data.data() + ((size_t)sy * (size_t)w + (size_t)x) * (size_t)bytes;
            rgba[(size_t)y * (size_t)w + (size_t)x] = 0xFF000000u | ((u32)p[2] << 16) | ((u32)p[1] << 8) | p[0];
        }
    }
    return true;
}

bool TimImportRGBA(TimInfo& t, int clutRow, const std::vector<u32>& img, int iw, int ih) {
    u8* px = t.raw.data() + t.imageOffset;
    if (t.bppMode == 2) {
        for (int y = 0; y < t.h; ++y) {
            for (int x = 0; x < t.w; ++x) {
                int sx = x * iw / t.w, sy = y * ih / t.h;
                u32 c = img[(size_t)sy * (size_t)iw + (size_t)sx];
                u16 r5 = (u16)((c >> 3) & 0x1F);
                u16 g5 = (u16)((c >> 11) & 0x1F);
                u16 b5 = (u16)((c >> 19) & 0x1F);
                u16 v = (u16)(r5 | (g5 << 5) | (b5 << 10));
                if ((c >> 24) < 128) v = 0;
                *(u16*)(px + ((size_t)y * (size_t)t.w + (size_t)x) * 2) = v;
            }
        }
        return true;
    }
    size_t clutBase = (size_t)clutRow * t.clutRowStride;
    if (clutBase >= t.clut.size()) return false;
    int rowColors = (t.bppMode == 0) ? 16 : 256;
    if (clutBase + (size_t)rowColors > t.clut.size()) rowColors = (int)(t.clut.size() - clutBase);
    if (rowColors <= 0) return false;
    std::vector<u32> pal((size_t)rowColors);
    for (int i = 0; i < rowColors; ++i) pal[(size_t)i] = Rgb555ToRgba(t.clut[clutBase + (size_t)i]);
    for (int y = 0; y < t.h; ++y) {
        for (int x = 0; x < t.w; ++x) {
            int sx = x * iw / t.w, sy = y * ih / t.h;
            u32 c = img[(size_t)sy * (size_t)iw + (size_t)sx];
            int best = 0, bestD = 0x7FFFFFFF;
            for (int i = 0; i < rowColors; ++i) {
                int dr = (int)(c & 0xFF) - (int)(pal[(size_t)i] & 0xFF);
                int dg = (int)((c >> 8) & 0xFF) - (int)((pal[(size_t)i] >> 8) & 0xFF);
                int db = (int)((c >> 16) & 0xFF) - (int)((pal[(size_t)i] >> 16) & 0xFF);
                int d = dr * dr + dg * dg + db * db;
                if (d < bestD) { bestD = d; best = i; }
            }
            if (t.bppMode == 0) {
                size_t idx = (size_t)y * (size_t)(t.w / 2) + (size_t)(x / 2);
                if (x & 1) px[idx] = (u8)((px[idx] & 0x0F) | ((best & 0xF) << 4));
                else px[idx] = (u8)((px[idx] & 0xF0) | (best & 0xF));
            } else {
                px[(size_t)y * (size_t)t.w + (size_t)x] = (u8)best;
            }
        }
    }
    return true;
}

std::string TimBaseName(const std::string& assetName) {
    std::string base = assetName;
    size_t slash = base.find_last_of("\\/");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return base;
}

const EditorState::DiscAsset* FindTimAsset(const EditorState& st, const std::string& nameOrKey) {
    if (nameOrKey.empty()) return nullptr;
    std::string base = nameOrKey;
    size_t hash = base.find('#');
    if (hash != std::string::npos) base = base.substr(0, hash);
    for (const auto& a : st.discAssets) {
        if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
        if (a.name == nameOrKey) return &a;
        if (TimBaseName(a.name) == base) return &a;
    }
    return nullptr;
}

// --- Hi-res PNG overrides (piece folder the port reads: gamedata/load/BG/<TIM>/0_0_<w-1>_<h-1>.png) ---

extern "C" void* tdefl_write_image_to_png_file_in_memory(const void* pImage, int w, int h, int num_chans, size_t* pLen_out);
extern "C" void mz_free(void* p);

bool WritePngRGBA(const std::string& path, int w, int h, const std::vector<u32>& rgba) {
    std::vector<u8> bytes((size_t)w * (size_t)h * 4);
    for (size_t i = 0; i < rgba.size(); ++i) {
        u32 c = rgba[i];
        bytes[i * 4 + 0] = (u8)(c & 0xFF);
        bytes[i * 4 + 1] = (u8)((c >> 8) & 0xFF);
        bytes[i * 4 + 2] = (u8)((c >> 16) & 0xFF);
        bytes[i * 4 + 3] = (u8)((c >> 24) & 0xFF);
    }
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory(bytes.data(), w, h, 4, &len);
    if (!png) return false;
    FILE* f = std::fopen(path.c_str(), "wb");
    bool ok = false;
    if (f) {
        ok = std::fwrite(png, 1, len, f) == len;
        std::fclose(f);
    }
    mz_free(png);
    return ok;
}

std::string HiresPiecePath(const std::string& timBase, int w, int h) {
    char name[96];
    std::snprintf(name, sizeof(name), "0_0_%d_%d.png", w - 1, h - 1);
    return (fs::path("gamedata") / "load" / "BG" / timBase / name).string();
}

void LoadLuaScript(EditorState& st) {
    fs::path p = fs::path("mods") / st.currentMod / "scripts" / "main.lua";
    FILE* f = std::fopen(p.string().c_str(), "rb");
    if (!f) { st.luaLoaded = true; return; }
    size_t n = std::fread(st.luaScriptBuf, 1, sizeof(st.luaScriptBuf) - 1, f);
    st.luaScriptBuf[n] = '\0';
    std::fclose(f);
    st.luaLoaded = true;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded %s", p.string().c_str());
}

void SaveLuaScript(EditorState& st) {
    std::error_code ec;
    fs::path dir = fs::path("mods") / st.currentMod / "scripts";
    fs::create_directories(dir, ec);
    fs::path p = dir / "main.lua";
    FILE* f = std::fopen(p.string().c_str(), "wb");
    if (!f) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "ERROR: Could not write %s", p.string().c_str());
        return;
    }
    std::fwrite(st.luaScriptBuf, 1, std::strlen(st.luaScriptBuf), f);
    std::fclose(f);
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Saved %s", p.string().c_str());
}

void LoadCamZonesFromSource(EditorState& st) {
    st.camZones.clear();
    st.selectedCamZone = -1;
    std::vector<std::string> candidates = {
        std::string("src/maps/") + st.currentMap + "/vc_road_data.h",
        std::string("../../src/maps/") + st.currentMap + "/vc_road_data.h",
        std::string("../src/maps/") + st.currentMap + "/vc_road_data.h",
    };
    char* base = SDL_GetBasePath();
    if (base) {
        candidates.push_back(std::string(base) + "../../src/maps/" + st.currentMap + "/vc_road_data.h");
        SDL_free(base);
    }

    FILE* f = nullptr;
    for (const auto& path : candidates) {
        f = std::fopen(path.c_str(), "rb");
        if (f) break;
    }
    if (!f) return;

    char line[512];
    EditorState::CamZone cur{};
    bool inSw = false, inRd = false, hasEntry = false;
    auto parseQ4 = [](const char* s, float& out) -> bool {
        const char* q = std::strstr(s, "Q4(");
        if (!q) return false;
        out = std::strtof(q + 3, nullptr);
        return true;
    };
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strstr(line, ".lim_sw")) { inSw = true; inRd = false; hasEntry = true; cur = {}; cur.camType = "VC_MV_CHASE"; }
        else if (std::strstr(line, ".lim_rd =")) { inRd = true; inSw = false; }
        else if (std::strstr(line, "},")) {
            if (inRd) { inRd = false; }
            else if (inSw) { inSw = false; }
            else if (hasEntry) {
                st.camZones.push_back(cur);
                hasEntry = false;
            }
        } else if (inSw) {
            if (std::strstr(line, ".min_hx")) parseQ4(line, cur.swMinX);
            if (std::strstr(line, ".max_hx")) parseQ4(line, cur.swMaxX);
            if (std::strstr(line, ".min_hz")) parseQ4(line, cur.swMinZ);
            if (std::strstr(line, ".max_hz")) parseQ4(line, cur.swMaxZ);
        } else if (inRd) {
            if (std::strstr(line, ".min_hx")) parseQ4(line, cur.rdMinX);
            if (std::strstr(line, ".max_hx")) parseQ4(line, cur.rdMaxX);
            if (std::strstr(line, ".min_hz")) parseQ4(line, cur.rdMinZ);
            if (std::strstr(line, ".max_hz")) parseQ4(line, cur.rdMaxZ);
        } else if (hasEntry && std::strstr(line, ".cam_mv_type")) {
            const char* eq = std::strchr(line, '=');
            if (eq) {
                std::string t = eq + 1;
                while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(t.begin());
                while (!t.empty() && (t.back() == ',' || t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
                if (!t.empty()) cur.camType = t;
            }
        }
    }
    if (hasEntry) st.camZones.push_back(cur);
    std::fclose(f);
}

void ParseIpdCollision(EditorState& st, const std::vector<u8>& data) {
    constexpr size_t C = 0x54;
    if (data.size() < C + 0x30) return;
    s32 px = *(const s32*)(data.data() + C);
    s32 pz = *(const s32*)(data.data() + C + 4);
    u32 bits = *(const u32*)(data.data() + C + 8);
    u8 svn = bits & 0xFF;
    u8 sfn = (bits >> 8) & 0xFF;
    u8 scn = (bits >> 16) & 0xFF;

    u32 o_sv = *(const u32*)(data.data() + C + 0x0C);
    u32 o_sf = *(const u32*)(data.data() + C + 0x10);
    u32 o_sc = *(const u32*)(data.data() + C + 0x14);

    float originX = px / 256.0f;
    float originZ = pz / 256.0f;

    // Parse walls (subcells, 10 bytes each) referencing split_verts (6 bytes each)
    if (svn > 0 && scn > 0 &&
        C + o_sv + (size_t)svn * 6 <= data.size() &&
        C + o_sc + (size_t)scn * 10 <= data.size()) {
        for (u8 i = 0; i < scn; ++i) {
            size_t wo = C + o_sc + (size_t)i * 10;
            u8 v0 = data[wo + 6];
            u8 v1 = data[wo + 7];
            if (v0 >= svn || v1 >= svn) continue;
            const s16* a = (const s16*)(data.data() + C + o_sv + (size_t)v0 * 6);
            const s16* b = (const s16*)(data.data() + C + o_sv + (size_t)v1 * 6);
            st.colWalls.push_back({
                originX + a[0] / 256.0f, -a[1] / 256.0f, -(originZ + a[2] / 256.0f),
                originX + b[0] / 256.0f, -b[1] / 256.0f, -(originZ + b[2] / 256.0f)
            });
        }
    }

    // Parse floors (surfaces, 12 bytes each)
    if (sfn > 0 && C + o_sf + (size_t)sfn * 12 <= data.size()) {
        for (u8 i = 0; i < sfn; ++i) {
            size_t fo = C + o_sf + (size_t)i * 12;
            const s16* f = (const s16*)(data.data() + fo);
            float tx = f[4] / 4096.0f;
            float tz = f[5] / 4096.0f;
            st.colFloors.push_back({
                originX + f[0] / 256.0f, -f[1] / 256.0f, -(originZ + f[2] / 256.0f), tx, tz
            });
        }
    }
}

bool LoadModObjects(EditorState& st) {
    fs::path file = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "editor_objects.json";
    FILE* f = std::fopen(file.string().c_str(), "rb");
    if (!f) return false;
    st.objects.clear();
    st.selectedIdx = -1;
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
        const char* idP = std::strstr(line, "\"id\": \"");
        const char* kindP = std::strstr(line, "\"kind\": \"");
        const char* posP = std::strstr(line, "\"pos\": [");
        const char* rotP = std::strstr(line, "\"rot\": [");
        const char* scaleP = std::strstr(line, "\"scale\": [");
        if (!idP || !kindP || !posP) continue;
        EditorObject o;
        const char* idEnd = std::strchr(idP + 7, '"');
        const char* kindEnd = std::strchr(kindP + 9, '"');
        if (!idEnd || !kindEnd) continue;
        o.id.assign(idP + 7, idEnd - (idP + 7));
        o.kind.assign(kindP + 9, kindEnd - (kindP + 9));
        std::sscanf(posP + 8, "%f, %f, %f", &o.pos[0], &o.pos[1], &o.pos[2]);
        if (rotP) std::sscanf(rotP + 8, "%f, %f, %f", &o.rot[0], &o.rot[1], &o.rot[2]);
        if (scaleP) std::sscanf(scaleP + 10, "%f, %f, %f", &o.scale[0], &o.scale[1], &o.scale[2]);
        auto readStrField = [&](const char* key, std::string& dst) {
            std::string pat = std::string("\"") + key + "\": \"";
            const char* p = std::strstr(line, pat.c_str());
            if (!p) return;
            p += pat.size();
            /* Decode JsonEscape's \n \r \t \" \\ while copying up to the closing
             * quote, so text written by SaveModObjects round-trips instead of
             * double-escaping on the next save. */
            std::string out;
            while (*p != '\0' && *p != '"') {
                char c = *p++;
                if (c == '\\' && *p != '\0') {
                    char e = *p++;
                    if (e == 'n') c = '\n';
                    else if (e == 'r') c = '\r';
                    else if (e == 't') c = '\t';
                    else c = e;
                }
                out += c;
            }
            dst = out;
        };
        readStrField("activation", o.activation);
        if (std::strstr(line, "\"once\": true")) o.once = true;
        if (std::strstr(line, "\"visible\": false")) o.visible = false;
        if (std::strstr(line, "\"locked\": true")) o.locked = true;
        readStrField("flag", o.flag);
        readStrField("text", o.text);
        readStrField("chara", o.chara);
        readStrField("item", o.item);
        readStrField("target_map", o.targetMap);
        if (const char* tp = std::strstr(line, "\"target_point\": ")) std::sscanf(tp + 16, "%d", &o.targetPoint);
        if (std::strstr(line, "\"has_target_pos\": true")) {
            const char* tpos = std::strstr(line, "\"target_pos\": [");
            if (tpos) {
                tpos += std::strlen("\"target_pos\": [");
                if (std::sscanf(tpos, "%f, %f, %f", &o.targetPos[0], &o.targetPos[1], &o.targetPos[2]) == 3)
                    o.hasTargetPos = true;
            }
        }
        if (const char* rp = std::strstr(line, "\"room\": ")) std::sscanf(rp + 8, "%d", &o.roomIdx);
        readStrField("weather_kind", o.weatherKind);
        readStrField("group", o.group);
        if (const char* sp = std::strstr(line, "\"slope\": [")) {
            sp += std::strlen("\"slope\": [");
            std::sscanf(sp, "%f, %f", &o.slope[0], &o.slope[1]);
        }
        if (const char* stp = std::strstr(line, "\"state\": ")) std::sscanf(stp + 9, "%d", &o.spawnState);
        st.objects.push_back(o);
    }
    std::fclose(f);
    st.unsaved = false;
    return true;
}

void EnsureGlobalPlmsLoaded(EditorState& st, const std::string& prefix) {
    if (st.loadedGlobalPrefix == prefix && !st.globalPlms.empty()) return;
    st.globalPlms.clear();
    st.loadedGlobalPrefix = prefix;
    std::string match = std::string("\\BG\\") + prefix;
    for (const auto& a : st.discAssets) {
        if (a.name.rfind(match, 0) == 0 &&
            a.name.find("GLB.PLM") != std::string::npos) {
            std::vector<u8> plmData;
            if (ReadFileFromBin(a.fileIdx, plmData) && plmData.size() >= 20 &&
                plmData[0] == 0x30 && plmData[1] == 0x06) {
                st.globalPlms.push_back(std::move(plmData));
            }
        }
    }
}

void LoadLMMeshFromDisc(EditorState& st, const EditorState::DiscAsset& asset, bool append = false, int filterModelIdx = -1) {
    std::vector<u8> data;
    if (!ReadFileFromBin(asset.fileIdx, data) || data.size() < 20) {
        if (!append) {
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Failed to read %s from bin.", asset.name.c_str());
        }
        return;
    }

    if (!append) {
        st.loadedMeshVerts.clear();
        st.loadedMeshTris.clear();
        st.colWalls.clear();
        st.colFloors.clear();
        st.billboards.clear();
        st.loadedMeshName = asset.name;
    }

    // Parse s_LmHeader (20 bytes): modelCount at +8, modelsOffset at +12
    // If this is an .IPD (magic 0x14), read lm_off at +4 and place each IpdModelInstance
    size_t lmBase = 0;
    bool isIpd = (data[0] == 0x14);
    if (isIpd) {
        lmBase = *(const u32*)(data.data() + 4);
        if (lmBase + 20 > data.size()) {
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Invalid lm_off in %s.", asset.name.c_str());
            return;
        }
        if (filterModelIdx >= 0) isIpd = false;
    }

    u8 matCount = data[lmBase + 3];
    u32 matsOff = (u32)lmBase + *(const u32*)(data.data() + lmBase + 4);

    u8 lmModelCount = data[lmBase + 8];
    u32 lmModelsOff = (u32)lmBase + *(const u32*)(data.data() + lmBase + 12);

    auto appendLmModel = [&](const std::vector<u8>& srcData, size_t srcLmBase, u8 m, const float rot[9], const float trans[3]) {
        if (srcLmBase + 20 > srcData.size()) return;
        u8 srcMatCount = srcData[srcLmBase + 3];
        u32 srcMatsOff = (u32)srcLmBase + *(const u32*)(srcData.data() + srcLmBase + 4);
        u32 srcModelsOff = (u32)srcLmBase + *(const u32*)(srcData.data() + srcLmBase + 12);

        size_t mOff = (size_t)srcModelsOff + (size_t)m * 16;
        if (mOff + 16 > srcData.size()) return;
        u8 meshCount = srcData[mOff + 8];
        u32 meshesOff = (u32)srcLmBase + *(const u32*)(srcData.data() + mOff + 12);
        for (u8 k = 0; k < meshCount; ++k) {
            size_t kOff = (size_t)meshesOff + (size_t)k * 24;
            if (kOff + 24 > srcData.size()) break;
            u8 primCount = srcData[kOff + 0];
            u8 vertCount = srcData[kOff + 1];
            u32 primsOff   = (u32)srcLmBase + *(const u32*)(srcData.data() + kOff + 4);
            u32 vertsXyOff = (u32)srcLmBase + *(const u32*)(srcData.data() + kOff + 8);
            u32 vertsZOff  = (u32)srcLmBase + *(const u32*)(srcData.data() + kOff + 12);

            u32 baseVert = (u32)st.loadedMeshVerts.size();
            for (u8 v = 0; v < vertCount; ++v) {
                size_t xyOff = (size_t)vertsXyOff + (size_t)v * 4;
                size_t zOff  = (size_t)vertsZOff  + (size_t)v * 2;
                if (xyOff + 4 > srcData.size() || zOff + 2 > srcData.size()) break;
                const s16* xy = (const s16*)(srcData.data() + xyOff);
                s16 z = *(const s16*)(srcData.data() + zOff);
                float lx = xy[0] / 256.0f;
                float ly = xy[1] / 256.0f;
                float lz = z / 256.0f;
                float wx = rot[0]*lx + rot[1]*ly + rot[2]*lz + trans[0];
                float wy = rot[3]*lx + rot[4]*ly + rot[5]*lz + trans[1];
                float wz = rot[6]*lx + rot[7]*ly + rot[8]*lz + trans[2];
                st.loadedMeshVerts.push_back({wx, -wy, -wz});
            }

            for (u8 p = 0; p < primCount; ++p) {
                size_t pOff = (size_t)primsOff + (size_t)p * 20;
                if (pOff + 20 > srcData.size()) break;
                u8 v0 = srcData[pOff + 12];
                u8 v1 = srcData[pOff + 13];
                u8 v2 = srcData[pOff + 14];
                u8 v3 = srcData[pOff + 15];
                if (v0 >= vertCount || v1 >= vertCount || v2 >= vertCount) continue;
                u16 clutRaw = *(const u16*)(srcData.data() + pOff + 2);
                int clutRow = (clutRaw >> 6) & 0xFF;
                u16 field6 = *(const u16*)(srcData.data() + pOff + 6);
                int matIdx = (field6 >> 8) & 0x7F;
                if (matIdx >= 0x40) matIdx -= 0x80;
                GLuint tid = 0;
                if (matIdx >= 0 && matIdx < srcMatCount) {
                    size_t mo = (size_t)srcMatsOff + (size_t)matIdx * 24;
                    if (mo + 8 <= srcData.size()) {
                        tid = GetOrLoadTIMByName(st, (const char*)(srcData.data() + mo), clutRow);
                    }
                }
                float tw = 256.0f, th = 256.0f;
                if (tid != 0) {
                    auto szIt = st.texSizeCache.find(tid);
                    if (szIt != st.texSizeCache.end()) {
                        tw = (float)szIt->second.first;
                        th = (float)szIt->second.second;
                    }
                }
                float u0 = srcData[pOff + 0] / tw, v0_uv = srcData[pOff + 1] / th;
                float u1 = srcData[pOff + 4] / tw, v1_uv = srcData[pOff + 5] / th;
                float u2 = srcData[pOff + 8] / tw, v2_uv = srcData[pOff + 9] / th;
                float u3 = srcData[pOff + 10] / tw, v3_uv = srcData[pOff + 11] / th;
                st.loadedMeshTris.push_back({baseVert + v0, baseVert + v1, baseVert + v2, u0, v0_uv, u1, v1_uv, u2, v2_uv, tid});
                if (v3 < vertCount && v3 != v2 && v3 != v0) {
                    // PSX POLY_FT4/GT4 vertices are in Z-order: (v0,v1,v2) + (v1,v2,v3)
                    st.loadedMeshTris.push_back({baseVert + v1, baseVert + v2, baseVert + v3, u1, v1_uv, u2, v2_uv, u3, v3_uv, tid});
                }
            }
        }
    };

    if (isIpd && data.size() >= 0x54) {
        ParseIpdCollision(st, data);
        // Ensure global .PLM archives for this map prefix are loaded (e.g., TH_GLB.PLM, THR_GLB.PLM)
        if (asset.name.size() >= 6 && asset.name.rfind("\\BG\\", 0) == 0) {
            EnsureGlobalPlmsLoaded(st, asset.name.substr(4, 2));
        }

        s8 cellX = (s8)data[2];
        s8 cellZ = (s8)data[3];
        float cellOffX = cellX * 40.0f;
        float cellOffZ = cellZ * 40.0f;
        u8 ipdModelCount = data[8];
        u8 bufferCount = data[9];
        u32 modelInfoOff = *(const u32*)(data.data() + 0x14);
        u32 modelBuffersOff = *(const u32*)(data.data() + 0x18);

        for (u8 b = 0; b < bufferCount; ++b) {
            size_t bOff = (size_t)modelBuffersOff + (size_t)b * 24;
            if (bOff + 24 > data.size()) break;
            u8 instN = data[bOff];
            u8 bbN = data[bOff + 1];
            u32 instOff = *(const u32*)(data.data() + bOff + 0x0C);
            u32 bbOff = *(const u32*)(data.data() + bOff + 0x10);
            for (u8 k = 0; k < bbN; ++k) {
                size_t bp = (size_t)bbOff + (size_t)k * 8;
                if (bp + 8 > data.size()) break;
                const s16* bxyz = (const s16*)(data.data() + bp);
                st.billboards.push_back({
                    bxyz[0] / 256.0f + cellOffX,
                    -bxyz[1] / 256.0f,
                    -(bxyz[2] / 256.0f + cellOffZ),
                    (int)((u8)bxyz[3] & 0xFF)
                });
            }
            for (u8 j = 0; j < instN; ++j) {
                size_t p = (size_t)instOff + (size_t)j * 36;
                if (p + 36 > data.size()) break;
                u32 infoIdx = *(const u32*)(data.data() + p);
                if (infoIdx >= ipdModelCount) continue;
                size_t infoOff = (size_t)modelInfoOff + (size_t)infoIdx * 16;
                if (infoOff + 12 > data.size()) continue;

                u8 isGlobalPlm = data[infoOff];
                const u8* targetName = data.data() + infoOff + 4;

                const std::vector<u8>* srcData = nullptr;
                size_t srcBase = 0;
                int matchedLm = -1;

                if (!isGlobalPlm) {
                    for (u8 m = 0; m < lmModelCount; ++m) {
                        size_t mOff = (size_t)lmModelsOff + (size_t)m * 16;
                        if (mOff + 8 > data.size()) break;
                        if (std::memcmp(targetName, data.data() + mOff, 8) == 0) {
                            srcData = &data;
                            srcBase = lmBase;
                            matchedLm = m;
                            break;
                        }
                    }
                } else {
                    for (const auto& plm : st.globalPlms) {
                        u8 gModelCount = plm[8];
                        u32 gModelsOff = *(const u32*)(plm.data() + 12);
                        for (u8 m = 0; m < gModelCount; ++m) {
                            size_t mOff = (size_t)gModelsOff + (size_t)m * 16;
                            if (mOff + 8 > plm.size()) break;
                            if (std::memcmp(targetName, plm.data() + mOff, 8) == 0) {
                                srcData = &plm;
                                srcBase = 0;
                                matchedLm = m;
                                break;
                            }
                        }
                        if (matchedLm >= 0) break;
                    }
                }
                if (matchedLm < 0 || !srcData) continue;

                const s16* r = (const s16*)(data.data() + p + 4);
                const s32* t = (const s32*)(data.data() + p + 0x18);
                float rot[9] = {
                    r[0]/4096.0f, r[1]/4096.0f, r[2]/4096.0f,
                    r[3]/4096.0f, r[4]/4096.0f, r[5]/4096.0f,
                    r[6]/4096.0f, r[7]/4096.0f, r[8]/4096.0f
                };
                float trans[3] = { t[0]/256.0f + cellOffX, t[1]/256.0f, t[2]/256.0f + cellOffZ };
                size_t vBefore = st.loadedMeshVerts.size();
                appendLmModel(*srcData, srcBase, (u8)matchedLm, rot, trans);
                if (st.loadedMeshVerts.size() > vBefore) {
                    char nmBuf[9]; std::memcpy(nmBuf, targetName, 8); nmBuf[8] = '\0';
                    for (int k = 7; k >= 0 && (nmBuf[k] == ' ' || nmBuf[k] == '\0'); --k) nmBuf[k] = '\0';
                    std::string instName = asset.name.substr(4, asset.name.size() - 8) + "/" + (nmBuf[0] ? nmBuf : "OBJ");
                    EditorState::WorldInstance wi;
                    wi.name = instName;
                    wi.pos[0] = trans[0]; wi.pos[1] = -trans[1]; wi.pos[2] = -trans[2];
                    wi.origPos[0] = wi.pos[0]; wi.origPos[1] = wi.pos[1]; wi.origPos[2] = wi.pos[2];
                    wi.vStart = vBefore;
                    wi.vEnd = st.loadedMeshVerts.size();
                    wi.minB[0]=wi.minB[1]=wi.minB[2]= 1e9f;
                    wi.maxB[0]=wi.maxB[1]=wi.maxB[2]=-1e9f;
                    for (size_t vi = wi.vStart; vi < wi.vEnd; ++vi) {
                        const auto& vv = st.loadedMeshVerts[vi];
                        wi.minB[0] = std::min(wi.minB[0], vv.x); wi.maxB[0] = std::max(wi.maxB[0], vv.x);
                        wi.minB[1] = std::min(wi.minB[1], vv.y); wi.maxB[1] = std::max(wi.maxB[1], vv.y);
                        wi.minB[2] = std::min(wi.minB[2], vv.z); wi.maxB[2] = std::max(wi.maxB[2], vv.z);
                    }
                    wi.cellX = cellX; wi.cellZ = cellZ;
                    wi.isGlobal = (isGlobalPlm != 0);
                    st.worldInstances.push_back(wi);
                }
            }
        }
    } else {
        const float idRot[9] = {1,0,0, 0,1,0, 0,0,1};
        const float zeroT[3] = {0,0,0};
        for (u8 m = 0; m < lmModelCount; ++m) {
            if (filterModelIdx >= 0 && (int)m != filterModelIdx) continue;
            appendLmModel(data, lmBase, m, idRot, zeroT);
        }
    }

    if (!append) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded %s (%zu verts, %zu tris).",
                      asset.name.c_str(), st.loadedMeshVerts.size(), st.loadedMeshTris.size());
    }
}

const char* GetMapIpdPrefix(const std::string& mapName) {
    // 100% matched to src/bodyprog/sys/map_info.c & src/maps/*/*_header.c
    if (mapName == "map0_s00" || mapName == "map0_s01" || mapName == "map2_s00" || mapName == "map2_s03") return "THR";
    if (mapName == "map0_s02" || mapName == "map2_s01" || mapName == "map2_s04" || mapName == "map4_s01" ||
        mapName == "map5_s02" || mapName == "map5_s03" || mapName == "map6_s01" || mapName.rfind("map7_", 0) == 0) return "ER";
    if (mapName == "map1_s00" || mapName == "map1_s01" || mapName == "map1_s06") return "SC";
    if (mapName.rfind("map1_", 0) == 0) return "SU";
    if (mapName == "map2_s02" || mapName == "map4_s00" || mapName == "map4_s06") return "SPR";
    if (mapName == "map4_s02" || mapName == "map4_s03" || mapName == "map4_s05") return "SPU";
    if (mapName == "map3_s00" || mapName == "map3_s01" || mapName == "map3_s06") return "HP";
    if (mapName.rfind("map3_", 0) == 0 || mapName == "map4_s04") return "HU";
    if (mapName == "map5_s00") return "DR";
    if (mapName == "map5_s01") return "RSR";
    if (mapName == "map6_s00" || mapName == "map6_s02") return "RSU";
    if (mapName == "map6_s03") return "DRU";
    if (mapName == "map6_s04" || mapName == "map6_s05") return "APU";
    return "THR";
}

FILE* OpenMapSourceHeader(const std::string& mapName, const char* fileName) {
    std::vector<std::string> candidates = {
        std::string("src/maps/") + mapName + "/" + fileName,
        std::string("../../src/maps/") + mapName + "/" + fileName,
        std::string("../src/maps/") + mapName + "/" + fileName,
    };
    if (char* base = SDL_GetBasePath()) {
        candidates.push_back(std::string(base) + "../../src/maps/" + mapName + "/" + fileName);
        SDL_free(base);
    }
    for (const auto& c : candidates) {
        if (FILE* f = std::fopen(c.c_str(), "rb")) return f;
    }
    return nullptr;
}

// Readable g_MapEventFuncs[eventParam] names from silent-hill-pc-keklick
// gamedata/maps/<map>/handlers.json, keyed by map and table index.
struct KekEventEntry { const char* map; int idx; const char* name; };
static const KekEventEntry kKekEventNames[] = {
        { "map0_s00", 0, "MapEvent_PlayEventSfx" },
        { "map0_s00", 2, "MapEvent_CutsceneOpening" },
        { "map0_s00", 3, "MapEvent_CutsceneCherylFootsteps0" },
        { "map0_s00", 4, "MapEvent_CutsceneCherylFootsteps1" },
        { "map0_s00", 5, "MapEvent_CutsceneCherylFootsteps2" },
        { "map0_s00", 6, "MapEvent_CutsceneCherylSpotted" },
        { "map0_s00", 7, "MapEvent_CutsceneCherylRedirect0" },
        { "map0_s00", 8, "MapEvent_CutsceneCherylRedirect1" },
        { "map0_s00", 9, "MapEvent_CutsceneCherylRedirect2" },
        { "map0_s00", 10, "MapEvent_CutsceneCherylRedirect3" },
        { "map0_s00", 11, "MapEvent_CutsceneCherylIntoTheAlley" },
        { "map0_s00", 12, "CutsceneCherylIntoFog" },
        { "map0_s00", 13, "MapEvent_CutsceneAlleyGetsDarker" },
        { "map0_s00", 14, "MapEvent_DeadEndMessage" },
        { "map0_s00", 15, "MapEvent_CutsceneAlleyNightmare" },
        { "map0_s00", 16, "MapEvent_AfterDeathReset" },
        { "map0_s01", 2, "MapEvent_CommonItemTake" },
        { "map0_s01", 3, "MapEvent_CafeCutscene" },
        { "map0_s01", 4, "MapEvent_ToBeContinued" },
        { "map0_s01", 5, "MapEvent_AirScreamerIntroCutscene" },
        { "map0_s01", 6, "MapEvent_KitchenKnifeItemTake" },
        { "map0_s01", 7, "MapEvent_FlashlightItemTake" },
        { "map0_s01", 8, "MapEvent_MapItemTake" },
        { "map0_s01", 9, "MapEvent_PocketRadioItemTake" },
        { "map0_s01", 10, "MapEvent_EmptyFunction" },
        { "map0_s01", 11, "MapEvent_AirScreamerDeath" },
        { "map0_s02", 2, "MapEvent_CommonItemTake" },
        { "map0_s02", 3, "MapEvent_EmptyFunction" },
        { "map0_s02", 4, "MapEvent_GasolineTankItemTake" },
        { "map0_s02", 5, "MapEvent_KatanaItemTake" },
        { "map0_s02", 6, "MapEvent_ChannelingStoneItemTake" },
        { "map1_s00", 0, "MapEvent_DoorJammed" },
        { "map1_s00", 1, "MapEvent_DoorLocked" },
        { "map1_s00", 2, "MapEvent_DoorUnlocked" },
        { "map1_s00", 3, "MapEvent_CommonItemTake" },
        { "map1_s00", 4, "MapEvent_GoldenSunEmptyReceptacleInspect" },
        { "map1_s00", 5, "MapEvent_GoldenSunFilledReceptacleInspect" },
        { "map1_s00", 6, "MapEvent_GoldenSunPlateInsert" },
        { "map1_s00", 7, "MapEvent_SilverMoonEmptyReceptacleInspect" },
        { "map1_s00", 8, "MapEvent_SilverMoonFilledReceptacleInspect" },
        { "map1_s00", 9, "MapEvent_SilverMoonPlateInsert" },
        { "map1_s00", 10, "MapEvent_ClockTowerInspect" },
        { "map1_s00", 11, "MapEvent_TowerDoorLocked" },
        { "map1_s00", 12, "MapEvent_Note1Read" },
        { "map1_s00", 13, "MapEvent_Note2Read" },
        { "map1_s00", 14, "MapEvent_Note3Read" },
        { "map1_s00", 15, "MapEvent_HatchDropToBasement" },
        { "map1_s00", 16, "MapEvent_HatchClimbFromBasement" },
        { "map1_s00", 17, "MapEvent_ReceptionPhotoInspect" },
        { "map1_s00", 18, "MapEvent_Boiler0" },
        { "map1_s00", 19, "MapEvent_Boiler1" },
        { "map1_s00", 20, "MapEvent_TownMapTake" },
        { "map1_s00", 21, "MapEvent_LibraryBookInspect" },
        { "map1_s00", 22, "MapEvent_PlayerControlReset" },
        { "map1_s00", 23, "MapEvent_Boiler2" },
        { "map1_s01", 0, "MapEvent_DoorJammed" },
        { "map1_s01", 1, "MapEvent_DoorLocked" },
        { "map1_s01", 2, "MapEvent_DoorUnlocked" },
        { "map1_s01", 3, "MapEvent_CommonItemTake" },
        { "map1_s01", 4, "MapEvent_HandStatueInspect" },
        { "map1_s01", 5, "MapEvent_ChemicalItemTake" },
        { "map1_s01", 6, "CutsceneLockerRoomEffect" },
        { "map1_s01", 7, "PickupGoldMedallion" },
        { "map1_s01", 8, "InspectPianoScore" },
        { "map1_s01", 9, "PianoPuzzle" },
        { "map1_s01", 10, "MapEvent_PianoInspect" },
        { "map1_s01", 11, "PickupSilverMedallion" },
        { "map1_s01", 12, "MapEvent_LockerInspect" },
        { "map1_s01", 13, "CutsceneLockerCat" },
        { "map1_s02", 0, "MapEvent_DoorJammed" },
        { "map1_s02", 1, "MapEvent_DoorLocked" },
        { "map1_s02", 2, "MapEvent_DoorUnlocked" },
        { "map1_s02", 3, "TakeCommonPickup" },
        { "map1_s02", 4, "MapEvent_LobbyKeyUse" },
        { "map1_s02", 5, "CutsceneCourtyardIntro" },
        { "map1_s02", 6, "InspectGoldPlaque" },
        { "map1_s02", 7, "InspectSilverPlaque" },
        { "map1_s02", 8, "MapEvent_PlayerStopMessage" },
        { "map1_s02", 9, "MapEvent_GameTrialOver" },
        { "map1_s02", 10, "InspectReceptionPlaques" },
        { "map1_s02", 11, "UsePictureCard" },
        { "map1_s02", 12, "PickupPictureCard" },
        { "map1_s02", 13, "PickupRubberBall" },
        { "map1_s02", 14, "CutscenePhoneCall" },
        { "map1_s02", 15, "PoolBoardTilt" },
        { "map1_s02", 16, "InspectLotteryMessage" },
        { "map1_s02", 17, "PickupShotgun" },
        { "map1_s02", 18, "RotatingGates" },
        { "map1_s02", 19, "MapEvent_LiftPlatform" },
        { "map1_s02", 20, "PickupClassroomKey" },
        { "map1_s02", 21, "CourtyardCutsceneEnd" },
        { "map1_s03", 0, "MapEvent_DoorJammed" },
        { "map1_s03", 1, "MapEvent_DoorLocked" },
        { "map1_s03", 2, "MapEvent_DoorUnlocked" },
        { "map1_s03", 3, "UseLibraryReserveKey" },
        { "map1_s03", 4, "UseClassroomKey" },
        { "map1_s03", 5, "TakeCommonPickup" },
        { "map1_s03", 6, "InspectDrainPipe" },
        { "map1_s03", 7, "InspectDrainHole" },
        { "map1_s03", 8, "MapEvent_DrainageValveInteract" },
        { "map1_s03", 9, "ReadMonsterLurksBook" },
        { "map1_s03", 10, "ReadLibraryFairyTale" },
        { "map1_s03", 11, "InspectEmptyLocker" },
        { "map1_s03", 12, "InspectLockerRoomLocker" },
        { "map1_s03", 13, "MapEvent_LockerDeadBodyCutscene" },
        { "map1_s03", 14, "PickupLibraryReserveKey" },
        { "map1_s03", 15, "UseRubberBall" },
        { "map1_s03", 16, "Cutscene_UfoChannelingStone" },
        { "map1_s04", 1, "MapEvent_DebugSoundTest" },
        { "map1_s05", 2, "Cutscene_CorridorLightFlash" },
        { "map1_s05", 3, "Cutscene_SplitHeadDefeated" },
        { "map1_s06", 0, "MapEvent_DoorJammed" },
        { "map1_s06", 1, "MapEvent_DoorLocked" },
        { "map1_s06", 2, "MapEvent_DoorUnlocked" },
        { "map1_s06", 3, "MapEvent_Nop" },
        { "map1_s06", 4, "Cutscene_OldTownBasement" },
        { "map1_s06", 5, "PickupKGordonKey" },
        { "map1_s06", 6, "Cutscene_ChurchBellMap" },
        { "map1_s06", 7, "MapEvent_BookNoteRead" },
        { "map1_s06", 8, "MapEvent_PaperMapTake" },
        { "map2_s00", 0, "MapEvent_DoorJammed" },
        { "map2_s00", 1, "MapEvent_DoorLocked" },
        { "map2_s00", 2, "MapEvent_CommonItemTake" },
        { "map2_s00", 3, "MapEvent_HealthDrinkInspect" },
        { "map2_s00", 4, "MapEvent_AtWaterWorks" },
        { "map2_s00", 5, "MapEvent_RockDrillTake" },
        { "map2_s00", 6, "MapEvent_ChainsawTake" },
        { "map2_s00", 7, "MapEvent_SteelPipeTake" },
        { "map2_s00", 8, "MapEvent_CutsceneExitCafe" },
        { "map2_s00", 9, "MapEvent_CherylsSketchbook" },
        { "map2_s00", 10, "InspectCherylsSketchbookPage" },
        { "map2_s00", 11, "MapEvent_DoghouseNote" },
        { "map2_s00", 12, "MapEvent_DoghouseKeyTake" },
        { "map2_s00", 13, "MapEvent_KeyOfLionTake" },
        { "map2_s00", 14, "MapEvent_KeyOfWoodmanTake" },
        { "map2_s00", 15, "MapEvent_KeyOfScarecrowTake" },
        { "map2_s00", 16, "MapEvent_HouseKeyUse" },
        { "map2_s00", 17, "MapEvent_DoorOfEclipseLocks" },
        { "map2_s00", 18, "MapEvent_DoorOfEclipseEnter" },
        { "map2_s00", 19, "MapEvent_KeyMapInspect" },
        { "map2_s00", 20, "MapEvent_KGordonKeyUse" },
        { "map2_s00", 21, "UseBridgeSwitchFirst" },
        { "map2_s00", 22, "UseBridgeSwitchAgain" },
        { "map2_s00", 23, "InspectWornLock" },
        { "map2_s00", 24, "InspectSwingingDoor" },
        { "map2_s00", 25, "MapEvent_PaperMapTake" },
        { "map2_s00", 26, "MapEvent_StreetSpawnVariant0" },
        { "map2_s00", 27, "MapEvent_StreetSpawnVariant1" },
        { "map2_s00", 28, "MapEvent_StreetSpawnVariant2" },
        { "map2_s00", 29, "MapEvent_NothingSpecial" },
        { "map2_s01", 0, "MapEvent_DoorJammed" },
        { "map2_s01", 1, "MapEvent_ChurchDoorLocked" },
        { "map2_s01", 2, "MapEvent_CommonItemTake" },
        { "map2_s01", 3, "Cutscene_DahliaAtChurch" },
        { "map2_s01", 4, "MapEvent_FlaurosTake" },
        { "map2_s01", 5, "MapEvent_DrawbridgeKeyTake" },
        { "map2_s02", 0, "MapEvent_DoorJammed" },
        { "map2_s02", 1, "MapEvent_DoorLocked" },
        { "map2_s02", 2, "MapEvent_AntiqueShopKeyUse" },
        { "map2_s02", 3, "MapEvent_CommonItemTake" },
        { "map2_s02", 4, "MapEvent_DarkenAndWait" },
        { "map2_s02", 5, "MapEvent_RoomEnterAmbientWait" },
        { "map2_s04", 0, "MapEvent_DoorJammed" },
        { "map2_s04", 1, "MapEvent_DoorLocked" },
        { "map2_s04", 2, "MapEvent_CommonItemTake" },
        { "map2_s04", 3, "MapEvent_PoliceMemoInspect" },
        { "map2_s04", 4, "MapEvent_PoliceChalkboardInspect" },
        { "map2_s04", 5, "MapEvent_PaperMapTake" },
        { "map2_s04", 6, "MapEvent_ShotgunTake" },
        { "map3_s00", 0, "MapEvent_DoorJammed" },
        { "map3_s00", 1, "MapEvent_DoorLocked" },
        { "map3_s00", 2, "MapEvent_Nop" },
        { "map3_s00", 3, "MapEvent_FirstAidKitTake" },
        { "map3_s00", 4, "CutsceneKaufmannHospital" },
        { "map3_s00", 5, "MapEvent_PaperMapTake" },
        { "map3_s01", 0, "MapEvent_DoorJammed" },
        { "map3_s01", 1, "MapEvent_DoorLocked" },
        { "map3_s01", 2, "MapEvent_CommonItemTake" },
        { "map3_s01", 3, "MapEvent_FirstAidKitTake" },
        { "map3_s01", 4, "MapEvent_BasementKeyUse" },
        { "map3_s01", 5, "ElevatorPanel" },
        { "map3_s01", 6, "MapEvent_UnknownLiquidInteract" },
        { "map3_s01", 7, "MapEvent_UseBottleOnLiquid" },
        { "map3_s01", 8, "MapEvent_PlasticBottleTake" },
        { "map3_s01", 9, "MapEvent_PaperMapTake0" },
        { "map3_s01", 10, "MapEvent_PaperMapTake1" },
        { "map3_s01", 11, "MapEvent_BasementKeyTake" },
        { "map3_s01", 12, "MapEvent_Generator0" },
        { "map3_s01", 13, "MapEvent_BgPictureMsgShow" },
        { "map3_s01", 14, "MapEvent_GeneratorRunningMessage" },
        { "map3_s02", 0, "MapEvent_DoorJammed" },
        { "map3_s02", 1, "MapEvent_DoorLocked" },
        { "map3_s02", 2, "MapEvent_Nop" },
        { "map3_s02", 3, "MapEvent_DarknessSfxEvent" },
        { "map3_s02", 4, "MapEvent_LightsGoOut" },
        { "map3_s02", 5, "Cutscene_AlessaStairway" },
        { "map3_s03", 0, "MapEvent_DoorJammed" },
        { "map3_s03", 1, "MapEvent_DoorLocked" },
        { "map3_s03", 2, "MapEvent_DoorUnlocked" },
        { "map3_s03", 3, "MapEvent_CommonItemTake" },
        { "map3_s03", 4, "MapEvent_PlateOfHatterTake" },
        { "map3_s03", 5, "MapEvent_PlateOfCatTake" },
        { "map3_s03", 6, "MapEvent_PlateOfTurtleTake" },
        { "map3_s03", 7, "MapEvent_PlateDoorPuzzle" },
        { "map3_s03", 8, "MapEvent_PlateSignRead" },
        { "map3_s03", 9, "MapEvent_LithographRead" },
        { "map3_s03", 10, "MapEvent_Lithograph2Read" },
        { "map3_s03", 11, "MapEvent_InstantFreeze" },
        { "map3_s03", 12, "MapEvent_LisaVideoTape" },
        { "map3_s03", 13, "MapEvent_BloodPackTake" },
        { "map3_s03", 14, "MapEvent_DisinfectingAlcoholTake" },
        { "map3_s03", 15, "MapEvent_LighterTake" },
        { "map3_s03", 16, "MapEvent_BasementStoreroomKeyTake" },
        { "map3_s03", 17, "MapEvent_BloodPackPour" },
        { "map3_s03", 18, "MapEvent_EmptyCageInspect" },
        { "map3_s03", 19, "MapEvent_ElectricWireInspect" },
        { "map3_s03", 20, "ElevatorPanel" },
        { "map3_s04", 0, "MapEvent_DoorJammed" },
        { "map3_s04", 1, "MapEvent_LockedDoorKnocking" },
        { "map3_s04", 2, "MapEvent_CommonItemTake" },
        { "map3_s04", 3, "UseExaminationRoomKey" },
        { "map3_s04", 4, "CutsceneHospitalLisa" },
        { "map3_s04", 5, "MapEvent_PlateOfQueenTake" },
        { "map3_s04", 6, "ElevatorPanel" },
        { "map3_s05", 0, "MapEvent_GrateDoorJammed" },
        { "map3_s05", 1, "MapEvent_DoorLocked" },
        { "map3_s05", 2, "MapEvent_CommonItemTake" },
        { "map3_s05", 3, "MapEvent_BasementStoreroomKeyUse" },
        { "map3_s05", 4, "MapEvent_IviesInspect" },
        { "map3_s05", 5, "MapEvent_CrawlUnderGrate" },
        { "map3_s05", 6, "MapEvent_VinesDisinfectantUse" },
        { "map3_s05", 7, "MapEvent_VinesAbsorbedAlcohol" },
        { "map3_s05", 8, "Cutscene_BurnVines" },
        { "map3_s05", 9, "MapEvent_VideoTapeTake" },
        { "map3_s05", 10, "MapEvent_AlessaVisionShow" },
        { "map3_s05", 11, "MapEvent_ExaminationRoomKeyTake" },
        { "map3_s05", 12, "Cutscene_AlessaConfrontation" },
        { "map3_s05", 13, "MapEvent_CabinetPush" },
        { "map3_s05", 14, "MapEvent_HammerTake" },
        { "map3_s05", 15, "MapEvent_GeneratorOn" },
        { "map3_s05", 16, "ElevatorPanel" },
        { "map3_s06", 0, "MapEvent_DoorJammed" },
        { "map3_s06", 1, "MapEvent_DoorLocked" },
        { "map3_s06", 2, "MapEvent_Nop" },
        { "map3_s06", 3, "MapEvent_CommonItemTake" },
        { "map3_s06", 4, "CutsceneHospitalDahlia" },
        { "map3_s06", 5, "MapEvent_PaperMapTake" },
        { "map3_s06", 6, "MapEvent_AntiqueShopKeyTake" },
        { "map3_s06", 7, "InspectNewspaper" },
        { "map4_s01", 0, "MapEvent_DoorJammed" },
        { "map4_s01", 2, "MapEvent_Nop" },
        { "map4_s01", 3, "Cutscene_AntiqueShopCybil" },
        { "map4_s01", 4, "Cutscene_HoleRoomDescent" },
        { "map4_s01", 5, "Cutscene_CybilFindsHarry" },
        { "map4_s01", 6, "MapEvent_PushCabinet" },
        { "map4_s01", 7, "Cutscene_SqsuScene" },
        { "map4_s01", 8, "MapEvent_AxeTake" },
        { "map4_s01", 9, "MapEvent_WallClockInspect" },
        { "map4_s02", 0, "MapEvent_DoorJammed" },
        { "map4_s02", 1, "MapEvent_DoorLocked" },
        { "map4_s02", 2, "MapEvent_Nop" },
        { "map4_s03", 0, "MapEvent_DoorJammed" },
        { "map4_s03", 1, "MapEvent_DoorLocked" },
        { "map4_s03", 2, "MapEvent_CommonItemTake" },
        { "map4_s03", 3, "PickupHuntingRifle" },
        { "map4_s03", 4, "Cutscene_TwinfeelerAttack" },
        { "map4_s03", 5, "Cutscene_TwinfeelerDive" },
        { "map4_s03", 6, "Cutscene_TvWallAwakens" },
        { "map4_s03", 7, "Cutscene_TwinfeelerTvMessage" },
        { "map4_s03", 8, "Event_TwinfeelerResumeAttack" },
        { "map4_s04", 0, "MapEvent_DoorJammed" },
        { "map4_s04", 1, "MapEvent_DoorLocked" },
        { "map4_s04", 2, "MapEvent_Nop" },
        { "map4_s04", 3, "MapEvent_CutsceneWhereAmI" },
        { "map4_s04", 4, "Cutscene_HospitalLisaTalk" },
        { "map4_s05", 0, "MapEvent_DoorJammed" },
        { "map4_s05", 1, "MapEvent_DoorLocked" },
        { "map4_s05", 2, "MapEvent_Nop" },
        { "map4_s05", 3, "MapEvent_CybilStairsScene" },
        { "map4_s05", 4, "MapEvent_CybilAimScene" },
        { "map4_s05", 5, "Cutscene_UfoChannelingStone" },
        { "map5_s00", 0, "MapEvent_DoorJammed" },
        { "map5_s00", 1, "MapEvent_DoorLocked" },
        { "map5_s00", 2, "MapEvent_SewerKeyUse" },
        { "map5_s00", 3, "MapEvent_CommonItemTake" },
        { "map5_s00", 4, "MapEvent_SewerKeyTake" },
        { "map5_s00", 5, "Cutscene_DrainKeyAmbush" },
        { "map5_s00", 6, "MapEvent_SewerLadderDown1" },
        { "map5_s00", 7, "MapEvent_SewerLadderUp1" },
        { "map5_s00", 8, "MapEvent_SewerLadderDown2" },
        { "map5_s00", 9, "MapEvent_SewerLadderUp2" },
        { "map5_s00", 10, "MapEvent_SewerLadderDown3" },
        { "map5_s00", 11, "MapEvent_PaperMapTake" },
        { "map5_s01", 0, "MapEvent_DoorJammed" },
        { "map5_s01", 1, "MapEvent_DoorLocked" },
        { "map5_s01", 2, "MapEvent_CommonItemTake" },
        { "map5_s01", 3, "Puzzle_DoorCodePanel" },
        { "map5_s01", 4, "MapEvent_PaperMapTake" },
        { "map5_s01", 5, "Puzzle_DialCode" },
        { "map5_s01", 6, "MapEvent_KaufmannKeyUse" },
        { "map5_s01", 7, "Cutscene_UfoChannelingStone" },
        { "map5_s02", 0, "MapEvent_DoorJammed" },
        { "map5_s02", 1, "MapEvent_DoorLocked" },
        { "map5_s02", 2, "MapEvent_CommonItemTake" },
        { "map5_s02", 3, "PushBox" },
        { "map5_s02", 4, "MapEvent_SafeKeyTake" },
        { "map5_s02", 5, "MapEvent_DiaryInspect" },
        { "map5_s02", 6, "UseSafeKey" },
        { "map5_s02", 7, "SafeReopen" },
        { "map5_s02", 8, "MapEvent_PictureInspect" },
        { "map5_s02", 9, "MapEvent_MemoInspect" },
        { "map5_s02", 10, "MapEvent_KaufmannBarFightCutscene" },
        { "map5_s02", 11, "KaufmannReceipt" },
        { "map5_s03", 0, "MapEvent_DoorJammed" },
        { "map5_s03", 1, "MapEvent_DoorLocked" },
        { "map5_s03", 2, "MapEvent_DoorUnlocked" },
        { "map5_s03", 3, "MapEvent_CommonItemTake" },
        { "map5_s03", 4, "MotorcycleKeyTake" },
        { "map5_s03", 5, "MotelKeyInspect" },
        { "map5_s03", 6, "MapEvent_MotelDiaryInspect" },
        { "map5_s03", 7, "MapEvent_MagnetTake" },
        { "map5_s03", 8, "Cutscene_GarageKaufmann" },
        { "map5_s03", 9, "SecondNewspaperRead" },
        { "map5_s03", 10, "PushShelf" },
        { "map6_s00", 2, "MapEvent_CommonItemTake" },
        { "map6_s00", 3, "Cutscene_OtherworldSpreads" },
        { "map6_s01", 0, "MapEvent_DoorJammed" },
        { "map6_s01", 1, "MapEvent_DoorLocked" },
        { "map6_s01", 2, "MapEvent_CommonItemTake" },
        { "map6_s01", 3, "Cutscene_LighthouseCybilDahlia" },
        { "map6_s01", 4, "Cutscene_LighthouseCybilLeaves" },
        { "map6_s01", 5, "Cutscene_LighthouseUfo" },
        { "map6_s02", 0, "MapEvent_DoorJammed" },
        { "map6_s02", 1, "MapEvent_DoorLocked" },
        { "map6_s02", 2, "MapEvent_Nop" },
        { "map6_s02", 3, "Cutscene_LighthouseAlessa" },
        { "map6_s02", 4, "Cutscene_ChannelingStoneUfo" },
        { "map6_s02", 5, "Cutscene_UfoEnding" },
        { "map6_s02", 6, "Cutscene_UfoEndingClear" },
        { "map6_s03", 2, "MapEvent_CommonItemTake" },
        { "map6_s03", 3, "Cutscene_HatchDescend" },
        { "map6_s03", 4, "Cutscene_HatchClimbUp" },
        { "map6_s03", 5, "MapEvent_PaperMapTake" },
        { "map6_s04", 2, "MapEvent_Nop" },
        { "map6_s04", 3, "Cutscene_CybilBossIntro" },
        { "map6_s04", 4, "Cutscene_CybilBossAims" },
        { "map6_s04", 5, "MapEvent_CybilBossFightResume" },
        { "map6_s04", 6, "Cutscene_CybilBossPhaseChange" },
        { "map6_s04", 7, "MapEvent_CutsceneCybilDeath" },
        { "map6_s04", 8, "Cutscene_CybilExorcism" },
        { "map6_s04", 9, "MapEvent_CutsceneIFiguredYoudShow" },
        { "map6_s04", 10, "Cutscene_AlessaLooksBack" },
        { "map7_s00", 0, "MapEvent_DoorJammed" },
        { "map7_s00", 1, "MapEvent_DoorLocked" },
        { "map7_s00", 2, "MapEvent_Nop" },
        { "map7_s00", 3, "Cutscene_HospitalLisa" },
        { "map7_s00", 4, "Cutscene_ElevatorSummons" },
        { "map7_s01", 0, "MapEvent_DoorJammed" },
        { "map7_s01", 1, "MapEvent_DoorLocked" },
        { "map7_s01", 2, "MapEvent_DoorUnlocked" },
        { "map7_s01", 3, "MapEvent_CommonItemTake" },
        { "map7_s01", 4, "MapEvent_DoorLocked81" },
        { "map7_s01", 5, "MapEvent_DoorLocked83" },
        { "map7_s01", 6, "MapEvent_DoorLocked85" },
        { "map7_s01", 7, "MapEvent_KeyOfOphielUse" },
        { "map7_s01", 8, "MapEvent_KeyOfHagithUse" },
        { "map7_s01", 9, "MapEvent_KeyOfPhalegUse" },
        { "map7_s01", 10, "MapEvent_VoiceMessageShow" },
        { "map7_s01", 11, "MapEvent_BirdCageInspect" },
        { "map7_s01", 12, "MapEvent_BirdCageKeyUse" },
        { "map7_s01", 13, "MapEvent_KeyOfPhalegTake" },
        { "map7_s01", 14, "MapEvent_WaterTapInspect" },
        { "map7_s01", 15, "MapEvent_FaucetJetsShow" },
        { "map7_s01", 16, "MapEvent_KeyOfOphielTake" },
        { "map7_s01", 17, "MapEvent_ClockKeyInspect" },
        { "map7_s01", 18, "MapEvent_StoneOfTimeUse" },
        { "map7_s01", 19, "MapEvent_KeyOfHagithTake" },
        { "map7_s01", 20, "MapEvent_AbusedDeskInspect" },
        { "map7_s01", 21, "MapEvent_PliersTake" },
        { "map7_s01", 22, "MapEvent_ScrewdriverTake" },
        { "map7_s01", 23, "MapEvent_LithographRead" },
        { "map7_s01", 24, "MapEvent_Lithograph3Read" },
        { "map7_s01", 25, "MapEvent_AlertDoorKeypad" },
        { "map7_s01", 26, "MapEvent_AmuletOfSolomonTake" },
        { "map7_s01", 27, "Cutscene_LisaNurseRoom" },
        { "map7_s01", 28, "Cutscene_BloodyLisaDoor" },
        { "map7_s01", 29, "MapEvent_LisaDiaryRead" },
        { "map7_s01", 30, "MapEvent_StonePanelPuzzle" },
        { "map7_s01", 31, "MapEvent_StoneOfTimeTake" },
        { "map7_s01", 32, "MapEvent_CrestOfMercuryTake" },
        { "map7_s01", 33, "MapEvent_RingOfContractTake" },
        { "map7_s01", 34, "MapEvent_CutsceneCherylRedirect3" },
        { "map7_s01", 35, "Cutscene_ArriveAtHospital" },
        { "map7_s01", 36, "MapEvent_ElectricWireInspect" },
        { "map7_s01", 37, "MapEvent_GhostAlessaSpawn" },
        { "map7_s01", 38, "MapEvent_Puzzle3x3HintView" },
        { "map7_s01", 39, "MapEvent_Puzzle3x3PhotoTake" },
        { "map7_s01", 40, "MapEvent_Puzzle3x3Door" },
        { "map7_s01", 41, "MapEvent_NewspaperRead" },
        { "map7_s01", 42, "MapEvent_PlantBookRead" },
        { "map7_s01", 43, "MapEvent_BirdCageKeyTake" },
        { "map7_s01", 44, "ElevatorPanel" },
        { "map7_s01", 45, "Cutscene_SlidingDoorsOpen" },
        { "map7_s01", 46, "MapEvent_EmptyCageInspect" },
        { "map7_s02", 0, "MapEvent_DoorJammed" },
        { "map7_s02", 1, "MapEvent_DoorLocked" },
        { "map7_s02", 2, "MapEvent_DoorUnlocked" },
        { "map7_s02", 3, "MapEvent_CommonItemTake" },
        { "map7_s02", 4, "MapEvent_DoorLocked86" },
        { "map7_s02", 5, "MapEvent_DoorLocked88" },
        { "map7_s02", 6, "MapEvent_KeyOfBethorUse" },
        { "map7_s02", 7, "MapEvent_KeyOfAratronUse" },
        { "map7_s02", 8, "MapEvent_LisaVideoTape" },
        { "map7_s02", 9, "Cutscene_GhostAlessaCorridor" },
        { "map7_s02", 10, "MapEvent_AnkhTake" },
        { "map7_s02", 11, "MapEvent_JellyBeansJar" },
        { "map7_s02", 12, "MapEvent_KeyOfBethorTake" },
        { "map7_s02", 13, "MapEvent_Empty13" },
        { "map7_s02", 14, "MapEvent_RafaelChainInspect" },
        { "map7_s02", 15, "MapEvent_MelchiorChainsDagger" },
        { "map7_s02", 16, "Cutscene_KitchenBloodsucker" },
        { "map7_s02", 17, "MapEvent_ChainsBloodsuckerScene" },
        { "map7_s02", 18, "MapEvent_ApparatusTogglePrompt" },
        { "map7_s02", 19, "MapEvent_Empty19" },
        { "map7_s02", 20, "MapEvent_CutsceneEverythingIsGoingAccording" },
        { "map7_s02", 21, "MapEvent_DiskOfOuroborosTake" },
        { "map7_s02", 22, "Cutscene_HallwayAlessaDahlia" },
        { "map7_s02", 23, "MapEvent_AbusedDeskInspect" },
        { "map7_s02", 24, "MapEvent_ScrewdriverTake" },
        { "map7_s02", 25, "MapEvent_LithographRead" },
        { "map7_s02", 26, "MapEvent_Lithograph3Read" },
        { "map7_s02", 27, "MapEvent_AmuletOfSolomonTake" },
        { "map7_s02", 28, "Cutscene_LisaNurseRoom" },
        { "map7_s02", 29, "Cutscene_BloodyLisaDoor" },
        { "map7_s02", 30, "MapEvent_LisaDiaryRead" },
        { "map7_s02", 31, "MapEvent_StonePanelPuzzle" },
        { "map7_s02", 32, "MapEvent_CrestOfMercuryTake" },
        { "map7_s02", 33, "MapEvent_RingOfContractTake" },
        { "map7_s02", 34, "MapEvent_CameraTake" },
        { "map7_s02", 35, "Cutscene_FuseBoxScrewdriver" },
        { "map7_s02", 36, "MapEvent_FuseBox" },
        { "map7_s02", 37, "MapEvent_Puzzle3x3HintView" },
        { "map7_s02", 38, "MapEvent_Puzzle3x3HintInspect" },
        { "map7_s02", 39, "MapEvent_Puzzle3x3Door" },
        { "map7_s02", 40, "MapEvent_NewspaperRead" },
        { "map7_s02", 41, "MapEvent_PlantBookRead" },
        { "map7_s02", 42, "ElevatorPanel" },
        { "map7_s02", 43, "MapEvent_AlessaPhotoInspect" },
        { "map7_s02", 44, "MapEvent_LastDoorSeals" },
        { "map7_s02", 45, "MapEvent_AlertDoorKeypad" },
        { "map7_s03", 2, "Cutscene_FinalBossIntro" },
        { "map7_s03", 3, "Cutscene_IncubusDeath" },
        { "map7_s03", 4, "Cutscene_EndingGood" },
        { "map7_s03", 5, "Cutscene_EndingBad" },
        { "map7_s03", 6, "Cutscene_EndingBadPlusCybil" },
        { "map7_s03", 7, "Cutscene_EndingStaffRoll" },
        { "map7_s03", 8, "Cutscene_EndingClear" },
};

const char* KekHandlerName(const std::string& map, int idx) {
    for (const auto& e : kKekEventNames) {
        if (e.idx == idx && map == e.map) return e.name;
    }
    return nullptr;
}

std::vector<std::string> GetAllOfficialEventNames() {
    std::vector<std::string> out;
    for (const auto& e : kKekEventNames) {
        if (!e.name || !*e.name) continue;
        std::string s = e.name;
        if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void LoadMapSpawnsAndPoints(EditorState& st) {
    st.mapSpawns.clear();
    st.selectedSpawnIdx = -1;
    st.mapPoints.clear();
    st.selectedPointIdx = -1;

    if (FILE* f = OpenMapSourceHeader(st.currentMap, "chara_spawns.h")) {
        char line[512];
        std::string curChara = "";
        int grp = -1, slot = 0;
        while (std::fgets(line, sizeof(line), f)) {
            const char* cm = std::strstr(line, "// Chara_");
            if (cm) { curChara = cm + 9; while (!curChara.empty() && (curChara.back() == '\r' || curChara.back() == '\n' || curChara.back() == ' ')) curChara.pop_back(); grp++; slot = 0; continue; }
            if (std::strstr(line, "    {") && curChara.empty()) { grp++; slot = 0; continue; }
            const char* qx = std::strstr(line, "Q12(");
            if (!qx) continue;
            const char* qa = std::strstr(line, "Q8_ANGLE(");
            const char* qz = std::strrchr(line, '(');
            if (!qa || !qz || qz <= qx) continue;
            EditorState::MapSpawnPoint sp;
            sp.chara = curChara.empty() ? ("SpawnGrp" + std::to_string(std::max(0, grp))) : curChara;
            sp.group = std::max(0, grp);
            sp.slot = slot++;
            std::sscanf(qx + 4, "%f", &sp.x);
            std::sscanf(qa + 9, "%f", &sp.rotDeg);
            std::sscanf(qz + 1, "%f", &sp.z);
            sp.z = -sp.z; // match right-handed editor coords
            // { Q12(x), Chara_xxx, Q8_ANGLE(rot), entryState, GameDifficulty_xxx, Q12(z) }
            if (const char* gd = std::strstr(line, "GameDifficulty_")) {
                if (std::strstr(gd, "Hard")) { sp.difficultyMin = 1; sp.difficulty = "hard"; }
                else if (std::strstr(gd, "Normal")) { sp.difficultyMin = 0; sp.difficulty = "normal+"; }
                else { sp.difficultyMin = -1; sp.difficulty = "easy+"; }
            } else if (std::strstr(line, "Hard")) sp.difficulty = "hard";
            else if (std::strstr(line, "Normal")) sp.difficulty = "normal+";
            else sp.difficulty = "easy+";
            if (const char* sc = std::strstr(line, "Chara_")) {
                const char* se = sc + 6;
                while (*se && ((*se >= 'A' && *se <= 'Z') || (*se >= 'a' && *se <= 'z') || (*se >= '0' && *se <= '9') || *se == '_')) ++se;
                sp.slotChara.assign(sc, (size_t)(se - sc));
            }
            // The 4th field is the entry state byte: the integer between the first comma after
            // Q8_ANGLE(...) and the next comma.
            {
                const char* afterAng = std::strchr(qa + 9, ')');
                if (afterAng) {
                    const char* c1 = std::strchr(afterAng, ',');
                    if (c1) {
                        const char* p = c1 + 1;
                        while (*p == ' ' || *p == '\t') ++p;
                        std::sscanf(p, "%d", &sp.entryState);
                    }
                }
            }
            st.mapSpawns.push_back(sp);
        }
        std::fclose(f);
    }

    if (FILE* f = OpenMapSourceHeader(st.currentMap, "map_points.h")) {
        char line[512];
        EditorState::MapPoint2d mp;
        bool hasX = false, hasZ = false;
        int idx = 0;
        while (std::fgets(line, sizeof(line), f)) {
            if (const char* px = std::strstr(line, ".positionX = Q12(")) { std::sscanf(px + 17, "%f", &mp.x); hasX = true; }
            if (const char* pz = std::strstr(line, ".positionZ = Q12(")) { std::sscanf(pz + 17, "%f", &mp.z); mp.z = -mp.z; hasZ = true; }
            if (const char* p0 = std::strstr(line, ".triggerParam0 = ")) std::sscanf(p0 + 17, "%d", &mp.param0);
            if (const char* p1 = std::strstr(line, ".triggerParam1 = ")) std::sscanf(p1 + 17, "%d", &mp.param1);
            if (const char* pm = std::strstr(line, ".paperMapIdx = ")) {
                std::string v(pm + 15);
                while (!v.empty() && (v.back()=='\r'||v.back()=='\n'||v.back()==','||v.back()==' ')) v.pop_back();
                mp.paperMap = v;
            }
            if (const char* ls = std::strstr(line, ".loadingScreenId = ")) {
                std::string v(ls + 20);
                while (!v.empty() && (v.back()=='\r'||v.back()=='\n'||v.back()==','||v.back()==' ')) v.pop_back();
                mp.loadingScreen = v;
            }
            if (std::strstr(line, "},") && hasX && hasZ) {
                mp.idx = idx++;
                st.mapPoints.push_back(mp);
                mp = EditorState::MapPoint2d{};
                hasX = hasZ = false;
            }
        }
        std::fclose(f);
    }

    st.mapEvents.clear();
    st.selectedEventIdx = -1;
    std::string evFile = st.currentMap + "_events_data.c";
    if (FILE* f = OpenMapSourceHeader(st.currentMap, evFile.c_str())) {
        char line[512];
        EditorState::MapEventInfo ev;
        bool inEv = false;
        int idx = 0;
        while (std::fgets(line, sizeof(line), f)) {
            if (std::strstr(line, "MAP_EVENTS")) continue;
            if (std::strstr(line, "    {")) { inEv = true; ev = EditorState::MapEventInfo{}; ev.idx = idx; continue; }
            if (!inEv) continue;
            if (const char* p = std::strstr(line, ".pointOfInterestIdx = ")) std::sscanf(p + 22, "%d", &ev.poi);
            if (const char* p = std::strstr(line, ".eventParam       = ")) std::sscanf(p + 20, "%d", &ev.param);
            else if (const char* p2 = std::strstr(line, ".eventParam      = ")) std::sscanf(p2 + 19, "%d", &ev.param);
            else if (const char* p3 = std::strstr(line, ".eventParam = ")) std::sscanf(p3 + 14, "%d", &ev.param);
            if (const char* cmt = std::strstr(line, "// `MapEvent_")) {
                const char* endC = std::strchr(cmt + 4, '`');
                if (endC && endC > cmt + 4) {
                    ev.handler.assign(cmt + 4, (size_t)(endC - (cmt + 4)));
                }
            }
            if (ev.handler.empty()) {
                if (const char* hc = std::strstr(line, "// `func_")) {
                    const char* endC = std::strchr(hc + 4, '`');
                    if (endC && endC > hc + 4) ev.handler.assign(hc + 4, (size_t)(endC - (hc + 4)));
                } else if (const char* hc2 = std::strstr(line, "// `MapEven")) {
                    const char* endC = std::strchr(hc2 + 4, '`');
                    if (endC && endC > hc2 + 4) ev.handler.assign(hc2 + 4, (size_t)(endC - (hc2 + 4)));
                }
            }
            if (const char* fP = std::strstr(line, ".disabledEventFlag")) {
                if (const char* eq = std::strchr(fP, '=')) {
                    std::string fl(eq + 1);
                    while (!fl.empty() && (fl.front()==' '||fl.front()=='\t')) fl.erase(fl.begin());
                    while (!fl.empty() && (fl.back()=='\r'||fl.back()=='\n'||fl.back()==','||fl.back()==' ')) fl.pop_back();
                    ev.flag = fl;
                }
            }
            if (const char* mP = std::strstr(line, "MapIdx_MAP")) {
                std::string mm(mP + 7);
                while (!mm.empty() && (mm.back()=='\r'||mm.back()=='\n'||mm.back()==','||mm.back()==' ')) mm.pop_back();
                for (char& ch : mm) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                ev.targetMap = mm;
            }
            if (const char* fP = std::strstr(line, ".requiredEventFlag")) {
                if (const char* eq = std::strchr(fP, '=')) {
                    std::string fl(eq + 1);
                    while (!fl.empty() && (fl.front()==' '||fl.front()=='\t')) fl.erase(fl.begin());
                    while (!fl.empty() && (fl.back()=='\r'||fl.back()=='\n'||fl.back()==','||fl.back()==' ')) fl.pop_back();
                    ev.reqFlag = fl;
                }
            }
            if (const char* tP = std::strstr(line, ".triggerType")) {
                if (const char* eq = std::strchr(tP, '=')) {
                    std::string tt(eq + 1);
                    while (!tt.empty() && (tt.front()==' '||tt.front()=='\t')) tt.erase(tt.begin());
                    while (!tt.empty() && (tt.back()=='\r'||tt.back()=='\n'||tt.back()==','||tt.back()==' ')) tt.pop_back();
                    ev.triggerType = tt;
                    if (tt.find("TouchAabb") != std::string::npos) ev.triggerKind = 1;
                    else if (tt.find("TouchFacing") != std::string::npos) ev.triggerKind = 2;
                    else if (tt.find("TouchObbFacing") != std::string::npos) ev.triggerKind = 3;
                    else if (tt.find("TouchObb") != std::string::npos) ev.triggerKind = 4;
                    else ev.triggerKind = 0;
                }
            }
            if (const char* aP = std::strstr(line, ".activationType")) {
                if (const char* eq = std::strchr(aP, '=')) {
                    if (std::strstr(eq, "Exclusive")) ev.activationType = 1;
                    else if (std::strstr(eq, "Button")) ev.activationType = 2;
                    else if (std::strstr(eq, "Item")) ev.activationType = 3;
                    else ev.activationType = 0;
                }
            }
            if (const char* ri = std::strstr(line, ".requiredItemId")) {
                if (const char* eq = std::strchr(ri, '=')) {
                    std::string v(eq + 1);
                    while (!v.empty() && (v.front()==' '||v.front()=='\t')) v.erase(v.begin());
                    while (!v.empty() && (v.back()=='\r'||v.back()=='\n'||v.back()==','||v.back()==' ')) v.pop_back();
                    ev.requiredItem = v;
                }
            }
            if (const char* sp = std::strstr(line, ".sfxPairIdx_8_19")) {
                if (const char* eq = std::strchr(sp, '=')) {
                    std::string v(eq + 1);
                    while (!v.empty() && (v.front()==' '||v.front()=='\t')) v.erase(v.begin());
                    while (!v.empty() && (v.back()=='\r'||v.back()=='\n'||v.back()==','||v.back()==' ')) v.pop_back();
                    ev.sfxPair = v;
                }
            }
            if (const char* f8 = std::strstr(line, ".flags_8_13")) {
                if (const char* eq = std::strchr(f8, '=')) std::sscanf(eq + 1, "%d", &ev.flags8_13);
            }
            if (const char* cr = std::strstr(line, ".field_8_24")) {
                if (const char* eq = std::strchr(cr, '=')) std::sscanf(eq + 1, "%d", &ev.cameraRail);
            }
            if (const char* sP = std::strstr(line, ".sysState")) {
                if (const char* eq = std::strchr(sP, '=')) {
                    std::string ss(eq + 1);
                    while (!ss.empty() && (ss.front()==' '||ss.front()=='\t')) ss.erase(ss.begin());
                    while (!ss.empty() && (ss.back()=='\r'||ss.back()=='\n'||ss.back()==','||ss.back()==' ')) ss.pop_back();
                    ev.sysState = ss;
                }
            }
            if (std::strstr(line, "SysState_LoadOverlay")) ev.kind = "door";
            else if (std::strstr(line, "SysState_ReadMessage")) ev.kind = "message";
            else if (std::strstr(line, "SysState_Fmv")) ev.kind = "fmv";
            else if (std::strstr(line, "SysState_EventCallback")) {
                ev.kind = (ev.flag.find("Pickup") != std::string::npos || ev.flag.find("Drink") != std::string::npos ||
                           ev.flag.find("Key") != std::string::npos || ev.flag.find("Ammo") != std::string::npos ||
                           ev.flag.find("Bullet") != std::string::npos) ? "item" : "event";
            }
            if (std::strstr(line, "    },")) {
                inEv = false;
                if (ev.kind.empty()) ev.kind = "event";
                if ((ev.kind == "event" || ev.kind == "item") &&
                    ev.sysState.find("EventCallback") != std::string::npos) {
                    bool readable = !ev.handler.empty() &&
                                    ev.handler.rfind("func_", 0) != 0 &&
                                    ev.handler.rfind("MapEven_", 0) != 0;
                    if (!readable) {
                        if (const char* kn = KekHandlerName(st.currentMap, ev.param)) ev.handler = kn;
                    }
                }
                {
                    const std::string& hn = !ev.handler.empty() ? ev.handler : ev.flag;
                    if (ev.kind == "event" && (hn.find("Item") != std::string::npos || hn.find("Pickup") != std::string::npos ||
                                               hn.find("Take") != std::string::npos))
                        ev.kind = "item";
                }
                if (ev.poi >= 0 && ev.poi < (int)st.mapPoints.size()) {
                    ev.x = st.mapPoints[ev.poi].x;
                    ev.y = 0.0f;
                    ev.z = st.mapPoints[ev.poi].z;
                    ev.hasPos = true;
                }
                if (ev.kind == "door") {
                    ev.label = "#" + std::to_string(ev.idx) + " -> " + (ev.targetMap.empty() ? "map" : ev.targetMap) + " point " + std::to_string(ev.param);
                } else if (ev.kind == "message") {
                    ev.label = "#" + std::to_string(ev.idx) + " message " + std::to_string(ev.param);
                } else if (ev.kind == "fmv") {
                    ev.label = "#" + std::to_string(ev.idx) + " fmv";
                } else if (!ev.handler.empty()) {
                    // Handler names already resolved via KekHandlerName (or a MapEvent_* comment); no alias rewrite needed.
                    ev.label = "#" + std::to_string(ev.idx) + " " + ev.handler;
                    if (ev.kind == "item") ev.label += " [item]";
                } else if (ev.kind == "item") {
                    ev.label = "#" + std::to_string(ev.idx) + " item " + std::to_string(ev.param);
                } else {
                    ev.label = "#" + std::to_string(ev.idx) + " event " + std::to_string(ev.param);
                }
                st.mapEvents.push_back(ev);
                idx++;
            }
        }
        std::fclose(f);
    }
}

void LoadPreviewPlm(EditorState& st, const EditorState::DiscAsset& asset, int subIdx = -1) {
    st.mvIsChara = false;
    st.mvSkelLines.clear();
    st.mvCharaAnms.clear();
    st.mvCurrentAsset = asset;
    st.mvSelectedSubIdx = subIdx;
    st.mvSubModels.clear();
    std::vector<u8> raw;
    if (ReadFileFromBin(asset.fileIdx, raw) && raw.size() >= 20) {
        size_t lmBase = 0;
        if (raw[0] == 0x14) lmBase = *(const u32*)(raw.data() + 4);
        if (lmBase + 20 <= raw.size() && raw[lmBase] == 0x30 && raw[lmBase + 1] == 0x06) {
            u8 mc = raw[lmBase + 8];
            u32 mOffBase = (u32)lmBase + *(const u32*)(raw.data() + lmBase + 12);
            for (u8 i = 0; i < mc; ++i) {
                size_t mo = (size_t)mOffBase + (size_t)i * 16;
                if (mo + 8 > raw.size()) break;
                char nm[9]; std::memcpy(nm, raw.data() + mo, 8); nm[8] = '\0';
                for (int k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
                st.mvSubModels.push_back(nm[0] ? nm : ("model_" + std::to_string(i)));
            }
        }
    }

    auto savedVerts = std::move(st.loadedMeshVerts);
    auto savedTris  = std::move(st.loadedMeshTris);
    auto savedName  = st.loadedMeshName;
    auto savedBB    = std::move(st.billboards);
    auto savedWI    = std::move(st.worldInstances);

    LoadLMMeshFromDisc(st, asset, false, subIdx);
    st.mvVerts = std::move(st.loadedMeshVerts);
    st.mvTris  = std::move(st.loadedMeshTris);
    st.mvAssetName = asset.name;

    if (!st.mvVerts.empty()) {
        float minX=1e9f, minY=1e9f, minZ=1e9f, maxX=-1e9f, maxY=-1e9f, maxZ=-1e9f;
        for (const auto& v : st.mvVerts) {
            minX = std::min(minX, v.x); maxX = std::max(maxX, v.x);
            minY = std::min(minY, v.y); maxY = std::max(maxY, v.y);
            minZ = std::min(minZ, v.z); maxZ = std::max(maxZ, v.z);
        }
        st.mvCenter[0] = (minX + maxX) * 0.5f;
        st.mvCenter[1] = (minY + maxY) * 0.5f;
        st.mvCenter[2] = (minZ + maxZ) * 0.5f;
        float dx = maxX - minX, dy = maxY - minY, dz = maxZ - minZ;
        st.mvRadius = std::max(0.25f, std::sqrt(dx*dx + dy*dy + dz*dz) * 0.5f);
    } else {
        st.mvCenter[0] = st.mvCenter[1] = st.mvCenter[2] = 0.0f;
        st.mvRadius = 1.0f;
    }

    st.loadedMeshVerts = std::move(savedVerts);
    st.loadedMeshTris  = std::move(savedTris);
    st.loadedMeshName  = savedName;
    st.billboards      = std::move(savedBB);
    st.worldInstances  = std::move(savedWI);
}

void DrawModelViewer3D(const EditorState& st, int winW, int winH) {
    if (st.mvVerts.empty() || st.mvRect.z <= 8.0f || st.mvRect.w <= 8.0f) return;
    int vx = (int)st.mvRect.x;
    int vy = winH - (int)(st.mvRect.y + st.mvRect.w);
    int vw = (int)st.mvRect.z;
    int vh = (int)st.mvRect.w;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);
    glViewport(vx, vy, vw, vh);
    glScissor(vx, vy, vw, vh);
    glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    float aspect = (float)vw / (float)vh;
    float zNear = 0.05f, zFar = 500.0f;
    float fH = std::tan(45.0f * 3.14159265f / 360.0f) * zNear;
    float fW = fH * aspect;
    glFrustum(-fW, fW, -fH, fH, zNear, zFar);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -st.mvRadius * 3.0f);
    glRotatef(st.mvPitch * 57.29578f, 1.0f, 0.0f, 0.0f);
    glRotatef(st.mvYaw * 57.29578f, 0.0f, 1.0f, 0.0f);
    glTranslatef(-st.mvCenter[0], -st.mvCenter[1], -st.mvCenter[2]);

    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.1f);
    GLuint curTex = (GLuint)-1;
    for (const auto& t : st.mvTris) {
        if (t.texId != curTex) {
            curTex = t.texId;
            if (curTex != 0 && st.mvLit) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, curTex);
                glColor3f(1.0f, 1.0f, 1.0f);
            } else {
                glDisable(GL_TEXTURE_2D);
                glColor3f(0.55f, 0.62f, 0.72f);
            }
        }
        const auto& a = st.mvVerts[t.i0];
        const auto& b = st.mvVerts[t.i1];
        const auto& c = st.mvVerts[t.i2];
        glBegin(GL_TRIANGLES);
        glTexCoord2f(t.u0, t.v0); glVertex3f(a.x, a.y, a.z);
        glTexCoord2f(t.u1, t.v1); glVertex3f(b.x, b.y, b.z);
        glTexCoord2f(t.u2, t.v2); glVertex3f(c.x, c.y, c.z);
        glEnd();
    }
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_ALPHA_TEST);

    if (st.mvWire) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glColor3f(0.45f, 0.90f, 1.0f);
        glBegin(GL_TRIANGLES);
        for (const auto& t : st.mvTris) {
            const auto& a = st.mvVerts[t.i0];
            const auto& b = st.mvVerts[t.i1];
            const auto& c = st.mvVerts[t.i2];
            glVertex3f(a.x, a.y, a.z);
            glVertex3f(b.x, b.y, b.z);
            glVertex3f(c.x, c.y, c.z);
        }
        glEnd();
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }

    if (st.mvShowSkel && !st.mvSkelLines.empty()) {
        glDisable(GL_DEPTH_TEST);
        glLineWidth(2.0f);
        glColor3f(1.0f, 0.85f, 0.25f);
        glBegin(GL_LINES);
        for (const auto& ln : st.mvSkelLines) {
            glVertex3f(ln.x0, ln.y0, ln.z0);
            glVertex3f(ln.x1, ln.y1, ln.z1);
        }
        glEnd();
        glLineWidth(1.0f);
        glEnable(GL_DEPTH_TEST);
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

struct CharaDef {
    const char* name;
    const char* ilmPath;
    const char* timPath;
    const char* anmPath;
    const char* anmPrefix;
};

// ---------------------------------------------------------------------------
// Named spawn AI states (the value sent as model.stateStep at spawn).
// Transcribed from each chara's Init/Update switch on model.stateStep:
//   src/maps/characters/<chara>.c — only the values the Init handles do
//   anything; unlisted values leave the AI in its unimplemented controlState.
// ---------------------------------------------------------------------------
struct SpawnStateEntry { int value; const char* label; };
struct SpawnStateInfo {
    const char* chara;
    const SpawnStateEntry* entries;
    int count;
    const char* note;
};

static const SpawnStateEntry kStIncubus[] = {
    { 10, "Arm & fight - attack loop" },
    { 11, "Armed: wait then attack" },
    { 5,  "Idle loop, anim 4" },
    { 3,  "Awaken -> idle loop" },
    { 2,  "Stand, anim 1" },
    { 1,  "Frozen, no update" },
    { 12, "Death" },
    { 13, "Dead pose" },
};
static const SpawnStateEntry kStUnknown23[] = {
    { 1, "Idle - no control" },
    { 2, "Attack" },
    { 3, "Attack (armed)" },
    { 4, "Intro -> attack" },
    { 5, "State 5" },
    { 6, "State 6" },
};
static const SpawnStateEntry kStTwinfeeler[] = {
    { 11, "Idle" },
    { 1,  "Walk forward" },
    { 2,  "State 2" },
    { 3,  "State 3" },
    { 4,  "State 4" },
    { 5,  "State 5" },
    { 6,  "State 6" },
    { 7,  "Stand" },
    { 8,  "Attack" },
    { 9,  "State 9" },
    { 10, "State 10" },
    { 12, "State 12" },
    { 13, "State 13" },
};
static const SpawnStateEntry kStAirScreamer[] = {
    { 12, "StandIdle" },
    { 0,  "WalkForward" },
    { 2,  "WalkForward" },
    { 3,  "Hover (variant)" },
    { 4,  "Walk on ground" },
    { 5,  "Hover" },
    { 6,  "Glide" },
    { 7,  "Glide (variant)" },
    { 8,  "StandBiteAttackEnd" },
    { 9,  "Hover, health x4" },
    { 10, "Glide, health -25%" },
    { 11, "Glide (variant)" },
};
static const SpawnStateEntry kStGroaner[] = {
    { 3, "Active - WalkForward" },
};
static const SpawnStateEntry kStStalker[] = {
    { 3,  "Active - notice/chase" },
    { 8,  "Active (variant)" },
    { 11, "Active (variant, flag)" },
    { 7,  "Active (variant, flag 11)" },
    { 6,  "Aggressive - grabs" },
    { 5,  "Hidden / unposed" },
    { 9,  "Special state, anim 27" },
    { 10, "Special state, anim 28" },
    { 17, "Special state, anim 14" },
};
static const SpawnStateEntry kStHangedScratcher[] = {
    { 3,  "RunForward (hanging)" },
    { 9,  "Hanging idle" },
    { 7,  "Hanging, anim 15" },
    { 14, "Hanging, anim 15" },
    { 6,  "Hanging, waits to jump" },
    { 17, "Hanging, timed jump" },
    { 18, "Jump down from wall" },
    { 19, "Emerge from water" },
    { 20, "Jump down from ceiling" },
};
static const SpawnStateEntry kStCreeper[] = {
    { 3,  "Leader (home area)" },
    { 13, "Leader (variant)" },
};
static const SpawnStateEntry kStFloatstinger[] = {
    { 4, "Active - hover + dive/spit" },
    { 3, "Intro / appear" },
};
static const SpawnStateEntry kStPuppetNurse[] = {
    { 1,  "Wander - palette 0, model 0 (default)" },
    { 4,  "Wander - palette 0, model 1" },
    { 7,  "Wander - palette 0, model 2" },
    { 10, "Approach - palette 0, model 0" },
    { 13, "Approach - palette 0, model 1" },
    { 16, "Approach - palette 0, model 2" },
    { 17, "Approach - palette 1, model 2" },
    { 19, "Aggressive - palette 0, model 0" },
    { 22, "Aggressive - palette 0, model 1" },
    { 25, "Aggressive - palette 0, model 2" },
};
static const SpawnStateEntry kStPuppetDoctor[] = {
    { 1,  "Wander" },
    { 10, "Approach" },
    { 19, "Aggressive" },
};
static const SpawnStateEntry kStBloodsucker[] = {
    { 17, "Idle anim" },
    { 18, "Active (health 1)" },
    { 19, "Active" },
    { 20, "Active" },
};
static const SpawnStateEntry kStSplitHead[] = {
    { 0, "Dormant - waits wake flag (always)" },
};

static const SpawnStateInfo kSpawnStateInfos[] = {
    { "Incubus", kStIncubus, 8, "State is the Incubus control state (Init copies stateStep into controlState)." },
    { "Unknown23", kStUnknown23, 6, "State is the Unknown23 control state." },
    { "Twinfeeler", kStTwinfeeler, 13, "Init copies stateStep into controlState (0 = Idle)." },
    { "AirScreamer", kStAirScreamer, 12, "All values are handled; anything unlisted starts in StandIdle." },
    { "NightFlutter", kStAirScreamer, 12, "Same state machine as AirScreamer." },
    { "Groaner", kStGroaner, 1, "Only 3 activates the AI; any other value leaves it stuck in Init." },
    { "Wormhead", kStGroaner, 1, "Same state machine as Groaner." },
    { "Stalker", kStStalker, 9, "Unlisted values leave the AI stuck in Init." },
    { "GreyChild", kStStalker, 9, "Same state machine as Stalker." },
    { "Mumbler", kStStalker, 9, "Same state machine as Stalker." },
    { "HangedScratcher", kStHangedScratcher, 9, "Unlisted values leave the AI stuck in Init." },
    { "Creeper", kStCreeper, 2, "Any value starts Idle; 3/13 adds the leader flag." },
    { "Floatstinger", kStFloatstinger, 2, "Only 3 and 4 are handled; any other value leaves it stuck in Init." },
    { "PuppetNurse", kStPuppetNurse, 10, "state = 1 + palette(0..2) + 3*variant(0..2) + 9*mode (0 wander, 1 approach, 2 aggressive)." },
    { "PuppetDoctor", kStPuppetDoctor, 3, "Same encoding as the nurse (mode only; palette/variant ignored)." },
    { "Bloodsucker", kStBloodsucker, 4, "Environmental leech; only 17-20 are handled by Init." },
    { "SplitHead", kStSplitHead, 1, "stateStep is ignored. SplitHead_Init always sets controlState 8 (dormant) and only leaves it when the wake EventFlag 130 is set - use a story editor_flag or the console." },
    { "LarvalStalker", nullptr, 0, "stateStep is ignored - always starts in Control_3." },
    { "Romper", nullptr, 0, "stateStep is ignored - always starts walking." },
    { "MonsterCybil", nullptr, 0, "stateStep is ignored - starts in its first control state." },
    { "Cat", nullptr, 0, "stateStep is ignored." },
    { "Chicken", nullptr, 0, "No AI exists on disc - renders as a statue." },
    { "LockerDeadBody", nullptr, 0, "AI only exists in map1_s03; elsewhere it renders as a prop." },
    { "Cybil", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "EndingCybil", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Cheryl", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Dahlia", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "EndingDahlia", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Lisa", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "BloodyLisa", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Alessa", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "GhostChildAlessa", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Incubator", nullptr, 0, "Scripted boss actor: needs map7_s03 script events." },
    { "BloodyIncubator", nullptr, 0, "Scripted boss actor: needs map7_s03 script events." },
    { "LittleIncubus", nullptr, 0, "Cutscene actor: scripted behaviour only." },
    { "Kaufmann", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "EndingKaufmann", nullptr, 0, "Cutscene actor: no free AI - scripted behaviour only." },
    { "Flauros", nullptr, 0, "Cutscene prop: no AI." },
    { "GhostDoctor", nullptr, 0, "Cutscene actor: scripted behaviour only." },
    { "Parasite", nullptr, 0, "Cutscene prop: no AI." },
};

static bool IsAsciiIeq(const std::string& a, const char* b) {
    size_t n = std::strlen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; ++i) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return false;
    }
    return true;
}

static const char* PickupWorldModelName(const std::string& item) {
    static const struct { const char* item; const char* model; } kMap[] = {
        { "KNIFE", "KNIFE_HI" }, { "KITCHENKNIFE", "KNIFE_HI" },
        { "PIPE", "IRONPIPE" }, { "STEELPIPE", "IRONPIPE" },
        { "HAMMER", "HAMMER_H" },
        { "CHAINSAW", "CHAINSAW" },
        { "ROCKDRILL", "DRILL_NE" }, { "DRILL", "DRILL_NE" },
        { "KATANA", "KATANA1_" },
        { "HANDGUN", "GUN_HIDE" },
        { "SHOTGUN", "SHOTGUN_" },
        { "RIFLE", "\\ITEM\\RIFLE.PLM" }, { "HUNTINGRIFLE", "\\ITEM\\RIFLE.PLM" },
        { "AXE", "\\ITEM\\AXE.PLM" },
        { "HYPERBLASTER", "\\ITEM\\HPRGUN.PLM" },
        { "HEALTHDRINK", "DRINK_NE" },
        { "FIRSTAID", "AIDKIT_N" }, { "FIRSTAIDKIT", "AIDKIT_N" },
        { "AMPOULE", "AMPULE_N" },
        { "HANDGUNAMMO", "BULLET_N" }, { "HANDGUNBULLETS", "BULLET_N" },
        { "RIFLEAMMO", "SHELL_NE" }, { "RIFLESHELLS", "SHELL_NE" },
        { "SHOTGUNAMMO", "SHOT_NEA" }, { "SHOTGUNSHELLS", "SHOT_NEA" },
        { "FLASHLIGHT", "FLASH_HI" },
        { "RADIO", "RADIO_HI" }, { "POCKETRADIO", "RADIO_HI" },
        { "GASOLINE", "GAS_HIDE" }, { "GAS", "GAS_HIDE" }, { "GASOLINETANK", "GAS_HIDE" },
        { "MAP", "MAP_HIDE" },
        { "LIGHTER", "LIGHTER_" },
        { "VIDEOTAPE", "TAPE_HID" },
        { "PICTURECARD", "PICT00_H" },
        { "RUBBERBALL", "BALL_HID" },
        { "DISINFECTINGALCOHOL", "ALCOHOL_" },
        { "PLATEOFTURTLE", "PLATE_HI" }, { "PLATEOFHATTER", "PLATE_HI" },
        { "PLATEOFCAT", "PLATE_HI" }, { "PLATEOFQUEEN", "PLATE_HI" },
        { "GOLDMEDALLION", "GOLD_HID" },
        { "SILVERMEDALLION", "SILVER_H" },
        { "RINGOFCONTRACT", "RING1_HI" },
        { "STONEOFTIME", "STONE_HI" },
        { "BLOODPACK", "BLOOD_NE" },
        { "CHANNELINGSTONE", "COSMO_HI" },
    };
    std::string up;
    for (char c : item) {
        if (c == ' ' || c == '\t') continue;
        up += (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    if (up.empty()) return nullptr;
    for (const auto& e : kMap) {
        if (up == e.item) return e.model;
    }
    if (up.size() >= 3 && up.compare(up.size() - 3, 3, "KEY") == 0) return "KEY_HIDE";
    return nullptr;
}

static const char* const kPickupItemPresets[] = {
    "HEALTHDRINK", "FIRSTAID", "AMPOULE",
    "HANDGUNBULLETS", "RIFLESHELLS", "SHOTGUNSHELLS",
    "HANDGUN", "SHOTGUN", "RIFLE", "HYPERBLASTER",
    "KNIFE", "PIPE", "HAMMER", "AXE", "CHAINSAW", "ROCKDRILL", "KATANA",
    "FLASHLIGHT", "RADIO", "GASOLINE", "MAP", "LIGHTER", "VIDEOTAPE",
    "KAUFMANNKEY", "LOBBYKEY", "HOUSEKEY",
};

static const SpawnStateInfo* FindSpawnStateInfo(const std::string& chara) {
    for (const auto& info : kSpawnStateInfos) {
        if (IsAsciiIeq(chara, info.chara)) return &info;
    }
    return nullptr;
}

static const char* SpawnStateLabel(const SpawnStateInfo* si, int value) {
    if (!si || !si->entries) return nullptr;
    for (int i = 0; i < si->count; ++i) {
        if (si->entries[i].value == value) return si->entries[i].label;
    }
    return nullptr;
}

static int FindSpawnDefaultState(const std::string& chara) {
    int cn = Pc_StoryMod_CharaCount();
    for (int i = 0; i < cn; ++i) {
        if (IsAsciiIeq(chara, Pc_StoryMod_CharaName(i))) return Pc_StoryMod_CharaDefaultState(i);
    }
    return -1;
}

static const CharaDef kCharaList[] = {
    { "Harry",            "\\CHARA\\HERO.ILM",  "\\CHARA\\HERO.TIM",   "\\ANIM\\HB_BASE.ANM", "\\ANIM\\HB_" },
    { "AirScreamer",      "\\CHARA\\BIRD.ILM",  "\\CHARA\\REBIRD.TIM", "\\ANIM\\BIRD.ANM",    "\\ANIM\\BIRD" },
    { "NightFlutter",     "\\CHARA\\BD2.ILM",   "\\CHARA\\BD2.TIM",    "\\ANIM\\BIRD.ANM",    "\\ANIM\\BIRD" },
    { "Groaner",          "\\CHARA\\DOG.ILM",   "\\CHARA\\DOG.TIM",    "\\ANIM\\DOG.ANM",     "\\ANIM\\DOG" },
    { "Wormhead",         "\\CHARA\\DG2.ILM",   "\\CHARA\\DG2.TIM",    "\\ANIM\\DOG.ANM",     "\\ANIM\\DOG" },
    { "LarvalStalker",    "\\CHARA\\CLD1.ILM",  "\\CHARA\\CLD1.TIM",   "\\ANIM\\CLD1.ANM",    "\\ANIM\\CLD" },
    { "Stalker",          "\\CHARA\\CLD2.ILM",  "\\CHARA\\CLD2.TIM",   "\\ANIM\\CLD2.ANM",    "\\ANIM\\CLD" },
    { "GreyChild",        "\\CHARA\\CLD3.ILM",  "\\CHARA\\CLD3.TIM",   "\\ANIM\\CLD2.ANM",    "\\ANIM\\CLD" },
    { "Mumbler",          "\\CHARA\\CLD4.ILM",  "\\CHARA\\CLD4.TIM",   "\\ANIM\\CLD2.ANM",    "\\ANIM\\CLD" },
    { "HangedScratcher",  "\\CHARA\\SLT.ILM",   "\\CHARA\\SLT.TIM",    "\\ANIM\\SLT.ANM",     "\\ANIM\\SLT" },
    { "Creeper",          "\\CHARA\\COC.ILM",   "\\CHARA\\COC.TIM",    "\\ANIM\\COC.ANM",     "\\ANIM\\COC" },
    { "Romper",           "\\CHARA\\JACK.ILM",  "\\CHARA\\JACK.TIM",   "\\ANIM\\JACK.ANM",    "\\ANIM\\JACK" },
    { "Chicken",          "\\CHARA\\CKN.ILM",   "\\CHARA\\CKN.TIM",    "\\ANIM\\CKN.ANM",     "\\ANIM\\CKN" },
    { "SplitHead",        "\\CHARA\\FAT.ILM",   "\\CHARA\\FAT.TIM",    "\\ANIM\\FAT.ANM",     "\\ANIM\\FAT" },
    { "Floatstinger",     "\\CHARA\\MTH.ILM",   "\\CHARA\\MOTH.TIM",   "\\ANIM\\MTH.ANM",     "\\ANIM\\MTH" },
    { "PuppetNurse",      "\\CHARA\\PRS.ILM",   "\\CHARA\\PRS.TIM",    "\\ANIM\\PRS.ANM",     "\\ANIM\\PRS" },
    { "PuppetDoctor",     "\\CHARA\\PRSD.ILM",  "\\CHARA\\PRSD.TIM",   "\\ANIM\\PRS.ANM",     "\\ANIM\\PRS" },
    { "Twinfeeler",       "\\CHARA\\WRM.ILM",   "\\CHARA\\WORM.TIM",   "\\ANIM\\WRM.ANM",     "\\ANIM\\WRM" },
    { "Bloodsucker",      "\\CHARA\\ROD.ILM",   "\\CHARA\\ROD.TIM",    "\\ANIM\\ROD.ANM",     "\\ANIM\\ROD" },
    { "Incubus",          "\\CHARA\\BOS.ILM",   "\\CHARA\\BOS.TIM",    "\\ANIM\\BOS.ANM",     "\\ANIM\\BOS" },
    { "MonsterCybil",     "\\CHARA\\MSB.ILM",   "\\CHARA\\MSB.TIM",    "\\ANIM\\MSB.ANM",     "\\ANIM\\MSB" },
    { "LockerDeadBody",   "\\CHARA\\DEAD.ILM",  "\\CHARA\\DEAD.TIM",   "\\ANIM\\DEAD.ANM",    "\\ANIM\\DEAD" },
    { "Cybil",            "\\CHARA\\SIBYL.ILM", "\\CHARA\\SIBYL.TIM",  "\\ANIM\\SBL.ANM",     "\\ANIM\\SBL" },
    { "EndingCybil",      "\\CHARA\\SIBYL.ILM", "\\CHARA\\SIBYL.TIM",  "\\ANIM\\SBL2.ANM",    "\\ANIM\\SBL" },
    { "Cheryl",           "\\CHARA\\SRL.ILM",   "\\CHARA\\SRL.TIM",    "\\ANIM\\SRL.ANM",     "\\ANIM\\SRL" },
    { "Cat",              "\\CHARA\\CAT.ILM",   "\\CHARA\\CAT.TIM",    "\\ANIM\\CAT.ANM",     "\\ANIM\\CAT" },
    { "Dahlia",           "\\CHARA\\DARIA.ILM", "\\CHARA\\DARIA.TIM",  "\\ANIM\\DA.ANM",      "\\ANIM\\DA" },
    { "EndingDahlia",     "\\CHARA\\DARIA.ILM", "\\CHARA\\DARIA.TIM",  "\\ANIM\\DA2.ANM",     "\\ANIM\\DA" },
    { "Lisa",             "\\CHARA\\LISA.ILM",  "\\CHARA\\LISA.TIM",   "\\ANIM\\LS.ANM",      "\\ANIM\\LS" },
    { "BloodyLisa",       "\\CHARA\\BLISA.ILM", "\\CHARA\\BLISA.TIM",  "\\ANIM\\BLS.ANM",     "\\ANIM\\BLS" },
    { "Alessa",           "\\CHARA\\AR.ILM",    "\\CHARA\\AR.TIM",     "\\ANIM\\AR.ANM",      "\\ANIM\\AR" },
    { "GhostChildAlessa", "\\CHARA\\TAR.ILM",   "\\CHARA\\TAR.TIM",    "\\ANIM\\TAR.ANM",     "\\ANIM\\TAR" },
    { "Incubator",        "\\CHARA\\MAR.ILM",   "\\CHARA\\MAR.TIM",    "\\ANIM\\MAR.ANM",     "\\ANIM\\MAR" },
    { "BloodyIncubator",  "\\CHARA\\BAR.ILM",   "\\CHARA\\BAR.TIM",    "\\ANIM\\BAR.ANM",     "\\ANIM\\BAR" },
    { "Kaufmann",         "\\CHARA\\KAU.ILM",   "\\CHARA\\KAU.TIM",    "\\ANIM\\KAU.ANM",     "\\ANIM\\KAU" },
    { "EndingKaufmann",   "\\CHARA\\KAU.ILM",   "\\CHARA\\KAU.TIM",    "\\ANIM\\KAU2.ANM",    "\\ANIM\\KAU" },
    { "Flauros",          "\\CHARA\\BFLU.ILM",  "\\CHARA\\BFLU.TIM",   "\\ANIM\\BFLU.ANM",    "\\ANIM\\BFLU" },
    { "LittleIncubus",    "\\CHARA\\LITL.ILM",  "\\CHARA\\LITL.TIM",   "\\ANIM\\LITL.ANM",    "\\ANIM\\LITL" },
    { "GhostDoctor",      "\\CHARA\\DOC.ILM",   "\\CHARA\\DOC.TIM",    "\\ANIM\\DOC.ANM",     "\\ANIM\\DOC" },
    { "Parasite",         "\\CHARA\\ICU.ILM",   "\\CHARA\\ICU.TIM",    "\\ANIM\\ICU.ANM",     "\\ANIM\\ICU" }
};

int FindDiscAssetFileIdx(const EditorState& st, const std::string& path) {
    for (const auto& a : st.discAssets) {
        if (a.name == path) return a.fileIdx;
    }
    return -1;
}

void EvalCharaPose(EditorState& st, bool recomputeBounds = false) {
    st.mvVerts.clear();
    st.mvTris.clear();
    st.mvSkelLines.clear();
    if (st.mvIlmData.size() < 20) return;
    if (st.mvIlmData[0] != 0x30 || st.mvIlmData[1] != 0x06) return;

    struct BoneXform { float r[9]; float t[3]; };
    std::vector<BoneXform> local(64), world(64);
    std::vector<int> parentIdx(64, 0);
    std::vector<bool> worldDone(64, false);
    for (int i = 0; i < 64; ++i) {
        local[i].r[0]=1; local[i].r[1]=0; local[i].r[2]=0;
        local[i].r[3]=0; local[i].r[4]=1; local[i].r[5]=0;
        local[i].r[6]=0; local[i].r[7]=0; local[i].r[8]=1;
        local[i].t[0]=local[i].t[1]=local[i].t[2]=0;
        world[i] = local[i];
    }
    worldDone[0] = true;
    int boneCount = 1;

    if (st.mvAnmData.size() >= 20) {
        const u8* ad = st.mvAnmData.data();
        u16 dataOffset = *(const u16*)(ad + 0x00);
        u8 transBoneCount = ad[0x03];
        u16 kfSize = *(const u16*)(ad + 0x04);
        boneCount = std::min((int)ad[0x06], 64);
        u32 activeBones = *(const u32*)(ad + 0x08);
        u16 kfCount = *(const u16*)(ad + 0x10);
        u8 scaleLog2 = ad[0x12];
        u8 rootYOffset = ad[0x13];
        st.mvAnimKeyframeCount = (int)kfCount;

        int kf0 = 0, kf1 = 0;
        float alpha = 0.0f;
        if (kfCount > 0) {
            float wrapped = std::fmod(std::max(0.0f, st.mvAnimTime), (float)kfCount);
            kf0 = (int)wrapped;
            kf1 = (kf0 + 1) % kfCount;
            alpha = wrapped - (float)kf0;
        }
        size_t f0Off = (size_t)dataOffset + (size_t)kfSize * (size_t)kf0;
        size_t f1Off = (size_t)dataOffset + (size_t)kfSize * (size_t)kf1;
        size_t rotOff = (size_t)transBoneCount * 3;
        float scaleMul = (float)(1 << std::min((int)scaleLog2, 12));

        for (int b = 1; b < boneCount; ++b) {
            size_t bpOff = 0x14 + (size_t)b * 6;
            if (bpOff + 6 > st.mvAnmData.size()) break;
            int parent = (int)(s8)ad[bpOff + 0];
            if (parent < 0 || parent >= boneCount || parent == b) parent = 0;
            parentIdx[b] = parent;
            int rotIdx = (int)(s8)ad[bpOff + 1];
            int transIdx = (int)(s8)ad[bpOff + 2];
            bool active = (b >= 32) ? true : ((activeBones & (1u << b)) != 0);

            for (int i = 0; i < 3; ++i) {
                if (transIdx < 0 || !active || kfSize == 0 || f0Off + transIdx*3 + 3 > st.mvAnmData.size() || f1Off + transIdx*3 + 3 > st.mvAnmData.size()) {
                    local[b].t[i] = ((float)(s8)ad[bpOff + 3 + i] * scaleMul) / 256.0f;
                } else {
                    float v0 = (float)(s8)ad[f0Off + transIdx*3 + i];
                    float v1 = (float)(s8)ad[f1Off + transIdx*3 + i];
                    float val = (v0 + (v1 - v0) * alpha) * scaleMul;
                    if (transIdx == 0 && i == 1) val -= (float)rootYOffset;
                    local[b].t[i] = val / 256.0f;
                }
            }

            if (rotIdx >= 0 && active && kfSize > 0 && f0Off + rotOff + rotIdx*9 + 9 <= st.mvAnmData.size() && f1Off + rotOff + rotIdx*9 + 9 <= st.mvAnmData.size()) {
                for (int i = 0; i < 9; ++i) {
                    float r0 = (float)(s8)ad[f0Off + rotOff + rotIdx*9 + i];
                    float r1 = (float)(s8)ad[f1Off + rotOff + rotIdx*9 + i];
                    local[b].r[i] = (r0 + (r1 - r0) * alpha) / 128.0f;
                }
            }
        }

        // Resolve world transforms safely regardless of parentBone ordering.
        std::function<void(int, int)> solveBone = [&](int b, int depth) {
            if (b <= 0 || b >= boneCount || worldDone[b] || depth > 64) return;
            int pIdx = parentIdx[b];
            solveBone(pIdx, depth + 1);
            const BoneXform& p = world[pIdx];
            const BoneXform& l = local[b];
            BoneXform& cur = world[b];
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    cur.r[r*3 + c] = p.r[r*3 + 0]*l.r[0*3 + c] + p.r[r*3 + 1]*l.r[1*3 + c] + p.r[r*3 + 2]*l.r[2*3 + c];
                }
                cur.t[r] = p.r[r*3 + 0]*l.t[0] + p.r[r*3 + 1]*l.t[1] + p.r[r*3 + 2]*l.t[2] + p.t[r];
            }
            worldDone[b] = true;
            st.mvSkelLines.push_back({p.t[0], -p.t[1], -p.t[2], cur.t[0], -cur.t[1], -cur.t[2]});
        };
        for (int b = 1; b < boneCount; ++b) solveBone(b, 0);
    }

    const std::vector<u8>& srcData = st.mvIlmData;
    u8 srcMatCount = srcData[3];
    u32 srcMatsOff = *(const u32*)(srcData.data() + 4);
    u8 lmModelCount = srcData[8];
    u32 lmModelsOff = *(const u32*)(srcData.data() + 12);
    u32 lmOrderOff = *(const u32*)(srcData.data() + 16);

    // PSX-style 256-slot shared scratch vertex buffer for cross-bone seam stitching.
    // Parts write their vertices at `modelHdr.vertexOffset + v`, and primitives index
    // directly into the scratch buffer (referencing neighbor bones' seam vertices).
    u32 scratchIdx[256];
    bool scratchValid[256];
    std::memset(scratchIdx, 0, sizeof(scratchIdx));
    std::memset(scratchValid, 0, sizeof(scratchValid));

    for (u8 oi = 0; oi < lmModelCount; ++oi) {
        u8 m = oi;
        if (st.mvUseModelOrder && lmOrderOff + oi < srcData.size()) {
            u8 ord = srcData[lmOrderOff + oi];
            if (ord < lmModelCount) m = ord;
        }
        size_t mOff = (size_t)lmModelsOff + (size_t)m * 16;
        if (mOff + 16 > srcData.size()) break;
        int boneIdx = (int)m;
        if (st.mvBoneFromName) {
            int tens = (int)srcData[mOff + 0] - '0';
            int ones = (int)srcData[mOff + 1] - '0';
            boneIdx = (tens >= 0 && tens < 10 && ones >= 0 && ones < 10) ? (tens * 10 + ones) : 0;
        }
        if (boneIdx < 0 || boneIdx >= boneCount) boneIdx = 0;
        const BoneXform& bx = world[boneIdx];

        u8 meshCount = srcData[mOff + 8];
        u8 vertOffset = srcData[mOff + 9];
        u32 meshesOff = *(const u32*)(srcData.data() + mOff + 12);
        for (u8 k = 0; k < meshCount; ++k) {
            size_t kOff = (size_t)meshesOff + (size_t)k * 24;
            if (kOff + 24 > srcData.size()) break;
            u8 primCount = srcData[kOff + 0];
            u8 vertCount = srcData[kOff + 1];
            u32 primsOff   = *(const u32*)(srcData.data() + kOff + 4);
            u32 vertsXyOff = *(const u32*)(srcData.data() + kOff + 8);
            u32 vertsZOff  = *(const u32*)(srcData.data() + kOff + 12);

            for (u8 v = 0; v < vertCount; ++v) {
                size_t xyOff = (size_t)vertsXyOff + (size_t)v * 4;
                size_t zOff  = (size_t)vertsZOff  + (size_t)v * 2;
                if (xyOff + 4 > srcData.size() || zOff + 2 > srcData.size()) break;
                const s16* xy = (const s16*)(srcData.data() + xyOff);
                s16 z = *(const s16*)(srcData.data() + zOff);
                float lx = xy[0] / 256.0f, ly = xy[1] / 256.0f, lz = z / 256.0f;
                float wx = bx.r[0]*lx + bx.r[1]*ly + bx.r[2]*lz + bx.t[0];
                float wy = bx.r[3]*lx + bx.r[4]*ly + bx.r[5]*lz + bx.t[1];
                float wz = bx.r[6]*lx + bx.r[7]*ly + bx.r[8]*lz + bx.t[2];
                u32 dstIdx = (u32)st.mvVerts.size();
                st.mvVerts.push_back({wx, -wy, -wz});
                u8 slot = (u8)((vertOffset + v) & 0xFF);
                scratchIdx[slot] = dstIdx;
                scratchValid[slot] = true;
            }

            for (u8 p = 0; p < primCount; ++p) {
                size_t pOff = (size_t)primsOff + (size_t)p * 20;
                if (pOff + 20 > srcData.size()) break;
                u8 v0 = srcData[pOff + 12], v1 = srcData[pOff + 13], v2 = srcData[pOff + 14], v3 = srcData[pOff + 15];
                if (!scratchValid[v0] || !scratchValid[v1] || !scratchValid[v2]) continue;
                u16 clutRaw = *(const u16*)(srcData.data() + pOff + 2);
                int clutRow = (clutRaw >> 6) & 0xFF;
                u16 field6 = *(const u16*)(srcData.data() + pOff + 6);
                int matIdx = (field6 >> 8) & 0x7F;
                if (matIdx >= 0x40) matIdx -= 0x80;
                GLuint tid = 0;
                if (matIdx >= 0 && matIdx < srcMatCount) {
                    size_t mo = (size_t)srcMatsOff + (size_t)matIdx * 24;
                    if (mo + 8 <= srcData.size()) {
                        tid = GetOrLoadTIMByName(st, (const char*)(srcData.data() + mo), clutRow);
                    }
                }
                float tw = 256.0f, th = 256.0f;
                if (tid != 0) {
                    auto szIt = st.texSizeCache.find(tid);
                    if (szIt != st.texSizeCache.end()) { tw = (float)szIt->second.first; th = (float)szIt->second.second; }
                }
                float u0 = srcData[pOff + 0] / tw, v0_uv = srcData[pOff + 1] / th;
                float u1 = srcData[pOff + 4] / tw, v1_uv = srcData[pOff + 5] / th;
                float u2 = srcData[pOff + 8] / tw, v2_uv = srcData[pOff + 9] / th;
                float u3 = srcData[pOff + 10] / tw, v3_uv = srcData[pOff + 11] / th;
                st.mvTris.push_back({scratchIdx[v0], scratchIdx[v1], scratchIdx[v2], u0, v0_uv, u1, v1_uv, u2, v2_uv, tid});
                if (v3 != 0xFF && scratchValid[v3] && v3 != v2 && v3 != v0) {
                    st.mvTris.push_back({scratchIdx[v1], scratchIdx[v2], scratchIdx[v3], u1, v1_uv, u2, v2_uv, u3, v3_uv, tid});
                }
            }
        }
    }

    if (recomputeBounds && !st.mvVerts.empty()) {
        float minX=1e9f, minY=1e9f, minZ=1e9f, maxX=-1e9f, maxY=-1e9f, maxZ=-1e9f;
        for (const auto& v : st.mvVerts) {
            minX = std::min(minX, v.x); maxX = std::max(maxX, v.x);
            minY = std::min(minY, v.y); maxY = std::max(maxY, v.y);
            minZ = std::min(minZ, v.z); maxZ = std::max(maxZ, v.z);
        }
        st.mvCenter[0] = (minX + maxX) * 0.5f;
        st.mvCenter[1] = (minY + maxY) * 0.5f;
        st.mvCenter[2] = (minZ + maxZ) * 0.5f;
        float dx = maxX - minX, dy = maxY - minY, dz = maxZ - minZ;
        st.mvRadius = std::max(0.4f, std::sqrt(dx*dx + dy*dy + dz*dz) * 0.55f);
    }
}

void LoadPreviewChara(EditorState& st, const CharaDef& cd, const std::string& overrideAnmPath = "") {
    st.mvIsChara = true;
    st.mvCharaName = cd.name;
    st.mvAssetName = cd.name;
    st.mvSubModels.clear();
    st.mvSelectedSubIdx = -1;
    st.mvAnimTime = 0.0f;
    st.mvAnimKeyframeCount = 0;

    int ilmIdx = FindDiscAssetFileIdx(st, cd.ilmPath);
    if (ilmIdx < 0 || !ReadFileFromBin(ilmIdx, st.mvIlmData)) {
        st.mvIlmData.clear();
        st.mvVerts.clear();
        st.mvTris.clear();
        st.mvRestVerts.clear();
        st.mvRestTris.clear();
        st.mvRestChara.clear();
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Failed to load %s", cd.ilmPath);
        return;
    }

    st.mvCharaAnms.clear();
    for (const auto& a : st.discAssets) {
        if (a.name.rfind(cd.anmPrefix, 0) == 0 && a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".ANM") {
            st.mvCharaAnms.push_back(a.name);
        }
    }
    if (st.mvCharaAnms.empty() && FindDiscAssetFileIdx(st, cd.anmPath) >= 0) {
        st.mvCharaAnms.push_back(cd.anmPath);
    }

    std::string chosenAnm = overrideAnmPath.empty() ? cd.anmPath : overrideAnmPath;
    st.mvCharaAnmPath = chosenAnm;
    int anmIdx = FindDiscAssetFileIdx(st, chosenAnm);
    if (anmIdx < 0 || !ReadFileFromBin(anmIdx, st.mvAnmData)) {
        st.mvAnmData.clear();
    }

    EvalCharaPose(st, true);
    st.mvRestVerts = st.mvVerts;
    st.mvRestTris = st.mvTris;
    st.mvRestChara = cd.name;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded character %s (%s, %d keyframes).",
                  cd.name, chosenAnm.c_str(), st.mvAnimKeyframeCount);
}

void LoadFullMap(EditorState& st, const char* prefix) {
    st.loadedMeshVerts.clear();
    st.loadedMeshTris.clear();
    st.colWalls.clear();
    st.colFloors.clear();
    st.billboards.clear();
    st.worldInstances.clear();
    st.selectedWorldIdx = -1;
    st.detectedRooms.clear();
    st.activeRoomFilter = -1;
    LoadCamZonesFromSource(st);
    LoadMapSpawnsAndPoints(st);
    st.loadedMeshName = std::string("FULL MAP (") + prefix + ")";
    int count = 0;
    std::string match = std::string("\\BG\\") + prefix;
    for (const auto& a : st.discAssets) {
        if (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".IPD" &&
            a.name.rfind(match, 0) == 0) {
            LoadLMMeshFromDisc(st, a, true);
            count++;
        }
    }
    // Detect available rooms/cells directly from loaded .IPD instances (for the top Room selector)
    {
        std::unordered_map<std::string, int> roomIdxByName;
        for (const auto& wi : st.worldInstances) {
            size_t sl = wi.name.find('/');
            std::string rname = (sl != std::string::npos) ? wi.name.substr(0, sl) : wi.name;
            auto it = roomIdxByName.find(rname);
            int ri;
            if (it == roomIdxByName.end()) {
                ri = (int)st.detectedRooms.size();
                roomIdxByName[rname] = ri;
                EditorState::DetectedRoom dr;
                dr.name = rname;
                dr.cellX = wi.cellX;
                dr.cellZ = wi.cellZ;
                st.detectedRooms.push_back(dr);
            } else {
                ri = it->second;
            }
            auto& dr = st.detectedRooms[ri];
            dr.cx += (wi.minB[0] + wi.maxB[0]) * 0.5f;
            dr.cy += (wi.minB[1] + wi.maxB[1]) * 0.5f;
            dr.cz += (wi.minB[2] + wi.maxB[2]) * 0.5f;
            dr.objCount++;
        }
        for (auto& dr : st.detectedRooms) {
            if (dr.objCount > 0) {
                dr.cx /= dr.objCount;
                dr.cy /= dr.objCount;
                dr.cz /= dr.objCount;
            }
        }
    }
    // Focus camera on the map's own first MapPoint (critical for multi-room ER/SC/HP interior archives!)
    if (!st.mapPoints.empty()) {
        st.camPos[0] = st.mapPoints[0].x;
        st.camPos[1] = 8.0f;
        st.camPos[2] = st.mapPoints[0].z + 12.0f;
        st.camPitch = -0.45f;
        st.camYaw = 0.0f;
    } else if (!st.camZones.empty()) {
        st.camPos[0] = (st.camZones[0].swMinX + st.camZones[0].swMaxX) * 0.5f;
        st.camPos[1] = 10.0f;
        st.camPos[2] = (st.camZones[0].swMinZ + st.camZones[0].swMaxZ) * 0.5f + 12.0f;
        st.camPitch = -0.45f;
        st.camYaw = 0.0f;
    }
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded %d .IPD cell(s) for %s (%zu spawns, %zu pts, %zu objs).",
                  count, prefix, st.mapSpawns.size(), st.mapPoints.size(), st.worldInstances.size());
}

struct MapEntry { const char* id; const char* group; const char* title; };
static const MapEntry kMapEntries[] = {
    { "map0_s00", "map0", "Old Silent Hill - intro sequence" },
    { "map0_s01", "map0", "Old Silent Hill - cafe" },
    { "map0_s02", "map0", "Old Silent Hill - bonus unlockable areas" },
    { "map1_s00", "map1", "Midwich Elementary School - 1F/2F (Normal)" },
    { "map1_s01", "map1", "Midwich Elementary School - courtyard / locker" },
    { "map1_s02", "map1", "Midwich Elementary School - Otherworld 1F/2F" },
    { "map1_s03", "map1", "Midwich Elementary School - Otherworld basement" },
    { "map1_s04", "map1", "Midwich Elementary School - boss (Split Head)" },
    { "map1_s05", "map1", "Midwich Elementary School - boiler (Otherworld)" },
    { "map1_s06", "map1", "Midwich Elementary School - boiler (Normal)" },
    { "map2_s00", "map2", "Old Silent Hill - streets" },
    { "map2_s01", "map2", "Church" },
    { "map2_s02", "map2", "Central Silent Hill - streets" },
    { "map2_s03", "map2", "Unused" },
    { "map2_s04", "map2", "Police station (Central Silent Hill)" },
    { "map3_s00", "map3", "Alchemilla Hospital - lobby / 1F" },
    { "map3_s01", "map3", "Alchemilla Hospital - 1F/2F/3F" },
    { "map3_s02", "map3", "Alchemilla Hospital - basement" },
    { "map3_s03", "map3", "Alchemilla Hospital - Otherworld" },
    { "map3_s04", "map3", "Alchemilla Hospital - examination" },
    { "map3_s05", "map3", "Alchemilla Hospital - nightmare" },
    { "map3_s06", "map3", "Alchemilla Hospital - antique shop" },
    { "map4_s00", "map4", "Central Silent Hill - mall / streets" },
    { "map4_s01", "map4", "Green Lion Antique Shop" },
    { "map4_s02", "map4", "Shopping Mall (Twinfeeler)" },
    { "map4_s03", "map4", "Otherworld Hospital / streets" },
    { "map4_s04", "map4", "Resort Area - streets" },
    { "map4_s05", "map4", "Annie's Bar" },
    { "map4_s06", "map4", "Norman's Motel" },
    { "map5_s00", "map5", "Sewers - level 1" },
    { "map5_s01", "map5", "Sewers - level 2" },
    { "map5_s02", "map5", "Sewers - exit" },
    { "map5_s03", "map5", "Sewers - Resort connection" },
    { "map6_s00", "map6", "Lakeside Amusement Park - entrance" },
    { "map6_s01", "map6", "Lakeside Amusement Park - carousel" },
    { "map6_s02", "map6", "Lakeside Amusement Park - streets" },
    { "map6_s03", "map6", "Resort Area - docks" },
    { "map6_s04", "map6", "Lighthouse" },
    { "map6_s05", "map6", "Lakeside - Cybil boss" },
    { "map7_s00", "map7", "Nowhere - corridors" },
    { "map7_s01", "map7", "Nowhere - Alessa's room" },
    { "map7_s02", "map7", "Nowhere - final area" },
    { "map7_s03", "map7", "Nowhere - final boss (Incubator/Incubus)" }
};

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

// Copies the file about to be replaced to <mod>/.editor_backups/<timestamp>/ and keeps the newest 20.
void BackupBeforeSave(const EditorState& st, const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return;
    std::time_t t = std::time(nullptr);
    char stamp[32] = "backup";
    if (std::tm* tm = std::localtime(&t)) std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", tm);
    fs::path backupsRoot = fs::path("mods") / st.currentMod / ".editor_backups";
    fs::path dst = backupsRoot / stamp / "maps" / st.currentMap / file.filename();
    fs::create_directories(dst.parent_path(), ec);
    fs::copy_file(file, dst, fs::copy_options::overwrite_existing, ec);
    std::vector<std::string> names;
    if (fs::exists(backupsRoot, ec)) {
        for (const auto& entry : fs::directory_iterator(backupsRoot, ec)) {
            if (entry.is_directory(ec)) names.push_back(entry.path().filename().string());
        }
    }
    std::sort(names.begin(), names.end());
    while (names.size() > 20) {
        fs::remove_all(backupsRoot / names.front(), ec);
        names.erase(names.begin());
    }
}

bool SaveModObjects(EditorState& st) {
    std::error_code ec;
    fs::path dir = fs::path("mods") / st.currentMod / "maps" / st.currentMap;
    fs::create_directories(dir, ec);
    fs::path file = dir / "editor_objects.json";
    BackupBeforeSave(st, file);

    FILE* f = std::fopen(file.string().c_str(), "wb");
    if (!f) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "ERROR: Could not write %s", file.string().c_str());
        return false;
    }

    std::fprintf(f, "{\n  \"format\": \"sh-editor-objects\",\n  \"version\": 1,\n  \"map\": \"%s\",\n  \"objects\": [\n",
                 JsonEscape(st.currentMap).c_str());
    for (size_t i = 0; i < st.objects.size(); ++i) {
        const auto& o = st.objects[i];
        std::fprintf(f,
            "    {\"id\": \"%s\", \"kind\": \"%s\", \"pos\": [%.3f, %.3f, %.3f], \"rot\": [%.3f, %.3f, %.3f], \"scale\": [%.3f, %.3f, %.3f], \"visible\": %s, \"locked\": %s, \"activation\": \"%s\", \"once\": %s, \"flag\": \"%s\", \"text\": \"%s\", \"chara\": \"%s\", \"state\": %d, \"item\": \"%s\", \"target_map\": \"%s\", \"target_point\": %d, \"target_pos\": [%.3f, %.3f, %.3f], \"has_target_pos\": %s, \"room\": %d, \"weather_kind\": \"%s\", \"group\": \"%s\", \"slope\": [%.4f, %.4f]}%s\n",
            JsonEscape(o.id).c_str(), JsonEscape(o.kind).c_str(),
            o.pos[0], o.pos[1], o.pos[2],
            o.rot[0], o.rot[1], o.rot[2],
            o.scale[0], o.scale[1], o.scale[2],
            o.visible ? "true" : "false", o.locked ? "true" : "false",
            JsonEscape(o.activation).c_str(), o.once ? "true" : "false",
            JsonEscape(o.flag).c_str(), JsonEscape(o.text).c_str(), JsonEscape(o.chara).c_str(), o.spawnState, JsonEscape(o.item).c_str(),
            JsonEscape(o.targetMap).c_str(), o.targetPoint,
            o.targetPos[0], o.targetPos[1], o.targetPos[2], o.hasTargetPos ? "true" : "false",
            o.roomIdx, JsonEscape(o.weatherKind).c_str(), JsonEscape(o.group).c_str(),
            o.slope[0], o.slope[1],
            (i + 1 < st.objects.size()) ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
    std::fclose(f);
    SyncCopyFile(st, fs::path("maps") / st.currentMap / "editor_objects.json", file);
    st.unsaved = false;
    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Saved %zu object(s) to %s", st.objects.size(), file.string().c_str());
    return true;
}

#ifndef SH_QT_EDITOR
void ApplyEditorStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 6.0f;
    style.ScrollbarRounding = 7.0f;
    style.PopupRounding = 6.0f;
    style.WindowPadding = ImVec2(11, 9);
    style.FramePadding = ImVec2(9, 5);
    style.ItemSpacing = ImVec2(9, 6);
    style.ItemInnerSpacing = ImVec2(6, 4);
    style.ScrollbarSize = 12.0f;
    style.GrabMinSize = 10.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;

    ImVec4* colors = style.Colors;
    const ImVec4 bg0(0.086f, 0.094f, 0.110f, 1.00f); // deepest (viewport-ish panels)
    const ImVec4 bg1(0.102f, 0.112f, 0.130f, 0.98f); // window
    const ImVec4 bg2(0.125f, 0.138f, 0.160f, 1.00f); // frames / buttons
    const ImVec4 bg3(0.165f, 0.184f, 0.215f, 1.00f); // hovered
    const ImVec4 accent(0.200f, 0.480f, 0.900f, 1.00f);
    const ImVec4 accentHi(0.260f, 0.560f, 0.980f, 1.00f);
    const ImVec4 txt(0.900f, 0.915f, 0.940f, 1.00f);

    colors[ImGuiCol_Text] = txt;
    colors[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.56f, 0.62f, 1.00f);
    colors[ImGuiCol_WindowBg] = bg1;
    colors[ImGuiCol_ChildBg] = ImVec4(0.078f, 0.086f, 0.102f, 0.95f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.118f, 0.130f, 0.152f, 0.98f);
    colors[ImGuiCol_Border] = ImVec4(0.190f, 0.212f, 0.250f, 1.00f);
    colors[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_FrameBg] = bg2;
    colors[ImGuiCol_FrameBgHovered] = bg3;
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.200f, 0.230f, 0.280f, 1.00f);
    colors[ImGuiCol_TitleBg] = bg0;
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.130f, 0.145f, 0.170f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed] = bg0;
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.092f, 0.100f, 0.118f, 1.00f);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.070f, 0.078f, 0.092f, 0.60f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.200f, 0.225f, 0.270f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.270f, 0.300f, 0.360f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive] = accent;
    colors[ImGuiCol_CheckMark] = ImVec4(0.350f, 0.650f, 1.000f, 1.00f);
    colors[ImGuiCol_SliderGrab] = ImVec4(0.300f, 0.550f, 0.950f, 1.00f);
    colors[ImGuiCol_SliderGrabActive] = accentHi;
    colors[ImGuiCol_Button] = ImVec4(0.160f, 0.180f, 0.215f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.230f, 0.300f, 0.420f, 1.00f);
    colors[ImGuiCol_ButtonActive] = accent;
    colors[ImGuiCol_Header] = ImVec4(0.170f, 0.215f, 0.300f, 0.85f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.230f, 0.300f, 0.420f, 0.95f);
    colors[ImGuiCol_HeaderActive] = accent;
    colors[ImGuiCol_Separator] = ImVec4(0.190f, 0.212f, 0.250f, 1.00f);
    colors[ImGuiCol_SeparatorHovered] = accent;
    colors[ImGuiCol_SeparatorActive] = accentHi;
    colors[ImGuiCol_Tab] = ImVec4(0.112f, 0.124f, 0.145f, 1.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.230f, 0.300f, 0.420f, 1.00f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.160f, 0.200f, 0.270f, 1.00f);
    colors[ImGuiCol_TabSelectedOverline] = accent;
    colors[ImGuiCol_TabDimmed] = ImVec4(0.100f, 0.110f, 0.128f, 1.00f);
    colors[ImGuiCol_TabDimmedSelected] = ImVec4(0.135f, 0.160f, 0.210f, 1.00f);
    colors[ImGuiCol_DockingPreview] = ImVec4(0.200f, 0.480f, 0.900f, 0.45f);
    colors[ImGuiCol_DockingEmptyBg] = bg0;
    colors[ImGuiCol_ResizeGrip] = ImVec4(0.200f, 0.480f, 0.900f, 0.25f);
    colors[ImGuiCol_ResizeGripHovered] = accent;
    colors[ImGuiCol_ResizeGripActive] = accentHi;
    colors[ImGuiCol_NavCursor] = accent;
    colors[ImGuiCol_TableHeaderBg] = ImVec4(0.130f, 0.148f, 0.175f, 1.00f);
    colors[ImGuiCol_TableBorderStrong] = ImVec4(0.190f, 0.212f, 0.250f, 1.00f);
    colors[ImGuiCol_TableBorderLight] = ImVec4(0.140f, 0.155f, 0.185f, 1.00f);
    colors[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
}
#endif

// Simple ray-AABB picking in world space
int PickObjectAtScreen(const EditorState& st, float mouseX, float mouseY, int winW, int winH) {
    if (winW <= 0 || winH <= 0) return -1;
    float ndcX = (2.0f * mouseX) / (float)winW - 1.0f;
    float ndcY = 1.0f - (2.0f * mouseY) / (float)winH;
    float aspect = (float)winW / (float)winH;
    float tanHalfFov = std::tan(55.0f * 3.14159265f / 360.0f);

    // View space ray
    float rx = ndcX * aspect * tanHalfFov;
    float ry = ndcY * tanHalfFov;
    float rz = -1.0f;

    // Rotate by camPitch (X) then camYaw (Y)
    float cp = std::cos(st.camPitch), sp = std::sin(st.camPitch);
    float cy = std::cos(st.camYaw), sy = std::sin(st.camYaw);

    float ry1 = ry * cp - rz * sp;
    float rz1 = ry * sp + rz * cp;
    float dirX = rx * cy + rz1 * sy;
    float dirY = ry1;
    float dirZ = -rx * sy + rz1 * cy;
    float len = std::sqrt(dirX * dirX + dirY * dirY + dirZ * dirZ);
    if (len > 1e-6f) { dirX /= len; dirY /= len; dirZ /= len; }

    int bestIdx = -1;
    float bestT = 1e9f;

    // Draw loaded .PLM/.LM mesh
    if (!st.loadedMeshTris.empty()) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, 0.1f);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        GLuint curTex = (GLuint)-1;
        for (const auto& t : st.loadedMeshTris) {
            if (t.texId != curTex) {
                curTex = t.texId;
                if (curTex != 0) {
                    glEnable(GL_TEXTURE_2D);
                    glBindTexture(GL_TEXTURE_2D, curTex);
                    glColor3f(1.0f, 1.0f, 1.0f);
                } else {
                    glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        if (st.part == PartMode::Points && !st.loadedMeshVerts.empty()) {
            glPointSize(4.0f);
            glColor3f(1.0f, 0.85f, 0.25f);
            glBegin(GL_POINTS);
            for (const auto& v : st.loadedMeshVerts) glVertex3f(v.x, v.y, v.z);
            glEnd();
            if (st.selectedVertIdx >= 0 && st.selectedVertIdx < (int)st.loadedMeshVerts.size()) {
                const auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
                glPointSize(9.0f);
                glColor3f(1.0f, 0.2f, 0.2f);
                glBegin(GL_POINTS);
                glVertex3f(sv.x, sv.y, sv.z);
                glEnd();
            }
        }
        if (st.part == PartMode::Faces && st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size()) {
            const auto& ft = st.loadedMeshTris[st.selectedTriIdx];
            const auto& a = st.loadedMeshVerts[ft.i0];
            const auto& b = st.loadedMeshVerts[ft.i1];
            const auto& c = st.loadedMeshVerts[ft.i2];
            glDisable(GL_DEPTH_TEST);
            glColor3f(1.0f, 0.85f, 0.15f);
            glBegin(GL_LINE_LOOP);
            glVertex3f(a.x, a.y, a.z);
            glVertex3f(b.x, b.y, b.z);
            glVertex3f(c.x, c.y, c.z);
            glEnd();
            glEnable(GL_DEPTH_TEST);
        }
                    glColor3f(0.28f, 0.30f, 0.33f);
                }
            }
            const auto& a = st.loadedMeshVerts[t.i0];
            const auto& b = st.loadedMeshVerts[t.i1];
            const auto& c = st.loadedMeshVerts[t.i2];
            glBegin(GL_TRIANGLES);
            glTexCoord2f(t.u0, t.v0); glVertex3f(a.x, a.y, a.z);
            glTexCoord2f(t.u1, t.v1); glVertex3f(b.x, b.y, b.z);
            glTexCoord2f(t.u2, t.v2); glVertex3f(c.x, c.y, c.z);
            glEnd();
        }
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);

        if (st.showWireframe || st.part == PartMode::Edges) {
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            glColor3f(0.45f, 0.92f, 1.0f);
            glBegin(GL_TRIANGLES);
            for (const auto& t : st.loadedMeshTris) {
                const auto& a = st.loadedMeshVerts[t.i0];
                const auto& b = st.loadedMeshVerts[t.i1];
                const auto& c = st.loadedMeshVerts[t.i2];
                glVertex3f(a.x, a.y, a.z);
                glVertex3f(b.x, b.y, b.z);
                glVertex3f(c.x, c.y, c.z);
            }
            glEnd();
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }

        // Selected vertices / faces highlight (Points and Faces part modes).
        if (st.part == PartMode::Points && !st.loadedMeshVerts.empty()) {
            glDisable(GL_TEXTURE_2D);
            glPointSize(4.0f);
            glColor3f(1.0f, 0.85f, 0.25f);
            glBegin(GL_POINTS);
            for (const auto& v : st.loadedMeshVerts) glVertex3f(v.x, v.y, v.z);
            glEnd();
            if (st.selectedVertIdx >= 0 && st.selectedVertIdx < (int)st.loadedMeshVerts.size()) {
                const auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
                glPointSize(9.0f);
                glColor3f(1.0f, 0.2f, 0.2f);
                glBegin(GL_POINTS);
                glVertex3f(sv.x, sv.y, sv.z);
                glEnd();
            }
            glPointSize(1.0f);
        }
        if (st.part == PartMode::Faces) {
            std::vector<int> faces = SelectedFaceIndices(st);
            if (!faces.empty()) {
                glDisable(GL_TEXTURE_2D);
                glDisable(GL_DEPTH_TEST);
                glColor3f(1.0f, 0.85f, 0.15f);
                glBegin(GL_LINES);
                for (int fi : faces) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    const auto& ft = st.loadedMeshTris[fi];
                    const auto& a = st.loadedMeshVerts[ft.i0];
                    const auto& b = st.loadedMeshVerts[ft.i1];
                    const auto& c = st.loadedMeshVerts[ft.i2];
                    glVertex3f(a.x, a.y, a.z); glVertex3f(b.x, b.y, b.z);
                    glVertex3f(b.x, b.y, b.z); glVertex3f(c.x, c.y, c.z);
                    glVertex3f(c.x, c.y, c.z); glVertex3f(a.x, a.y, a.z);
                }
                glEnd();
                glEnable(GL_DEPTH_TEST);
            }
        }
    } else if (!st.loadedMeshVerts.empty()) {
        glPointSize(3.0f);
        glColor3f(0.35f, 0.90f, 1.0f);
        glBegin(GL_POINTS);
        for (const auto& v : st.loadedMeshVerts) {
            glVertex3f(v.x, v.y, v.z);
        }
        glEnd();
    }

    // Draw IPD collision overlay (orange walls + 0.5m band, green floor markers)
    if (st.showCollision) {
        if (!st.colWalls.empty()) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glColor4f(0.95f, 0.50f, 0.12f, 0.25f);
            glBegin(GL_QUADS);
            for (const auto& w : st.colWalls) {
                glVertex3f(w.x0, w.y0, w.z0);
                glVertex3f(w.x1, w.y1, w.z1);
                glVertex3f(w.x1, w.y1 + 0.5f, w.z1);
                glVertex3f(w.x0, w.y0 + 0.5f, w.z0);
            }
            glEnd();
            glColor3f(1.0f, 0.55f, 0.10f);
            glBegin(GL_LINES);
            for (const auto& w : st.colWalls) {
                glVertex3f(w.x0, w.y0 + 0.02f, w.z0);
                glVertex3f(w.x1, w.y1 + 0.02f, w.z1);
                glVertex3f(w.x0, w.y0 + 0.5f, w.z0);
                glVertex3f(w.x1, w.y1 + 0.5f, w.z1);
            }
            glEnd();
            glDisable(GL_BLEND);
        }
        if (!st.colFloors.empty()) {
            glColor3f(0.20f, 0.90f, 0.35f);
            glBegin(GL_LINES);
            for (const auto& fl : st.colFloors) {
                float r = 0.25f;
                glVertex3f(fl.x - r, fl.y + 0.03f, fl.z);
                glVertex3f(fl.x + r, fl.y + 0.03f, fl.z);
                glVertex3f(fl.x, fl.y + 0.03f, fl.z - r);
                glVertex3f(fl.x, fl.y + 0.03f, fl.z + r);
            }
            glEnd();
        }
    }

    // Draw IPD tree canopies (Gfx_BillboardDraw sprites from BG_ETC.TIM).
    DrawLeafBillboards(st);

    // Draw camera zones (vc_road_data.h) in blue (selected in yellow)
    if (st.showCameras && !st.camZones.empty()) {
        for (int i = 0; i < (int)st.camZones.size(); ++i) {
            const auto& z = st.camZones[i];
            bool sel = (i == st.selectedCamZone);
            float y = 0.15f;
            glColor3f(sel ? 1.0f : 0.25f, sel ? 0.90f : 0.60f, sel ? 0.20f : 1.0f);
            glBegin(GL_LINE_LOOP);
            glVertex3f(z.swMinX, y, -z.swMinZ);
            glVertex3f(z.swMaxX, y, -z.swMinZ);
            glVertex3f(z.swMaxX, y, -z.swMaxZ);
            glVertex3f(z.swMinX, y, -z.swMaxZ);
            glEnd();
            if (sel) {
                glColor3f(1.0f, 0.95f, 0.4f);
                glBegin(GL_LINE_LOOP);
                glVertex3f(z.rdMinX, y + 0.1f, -z.rdMinZ);
                glVertex3f(z.rdMaxX, y + 0.1f, -z.rdMinZ);
                glVertex3f(z.rdMaxX, y + 0.1f, -z.rdMaxZ);
                glVertex3f(z.rdMinX, y + 0.1f, -z.rdMaxZ);
                glEnd();
            }
        }
    }

    for (int i = 0; i < (int)st.objects.size(); ++i) {
        const auto& obj = st.objects[i];
        if (!obj.visible || obj.locked) continue;

        float hx = 0.5f * std::max(0.2f, std::fabs(obj.scale[0]));
        float hy = 0.5f * std::max(0.2f, std::fabs(obj.scale[1]));
        float hz = 0.5f * std::max(0.2f, std::fabs(obj.scale[2]));
        float cx = obj.pos[0];
        float cy_box = obj.pos[1] + hy;
        float cz = obj.pos[2];

        float tmin = 0.0f, tmax = 1000.0f;
        auto slab = [&](float ro, float rd, float bmin, float bmax) {
            if (std::fabs(rd) < 1e-6f) return (ro >= bmin && ro <= bmax);
            float t1 = (bmin - ro) / rd;
            float t2 = (bmax - ro) / rd;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            return tmin <= tmax;
        };

        if (slab(st.camPos[0], dirX, cx - hx, cx + hx) &&
            slab(st.camPos[1], dirY, cy_box - hy, cy_box + hy) &&
            slab(st.camPos[2], dirZ, cz - hz, cz + hz)) {
            if (tmin < bestT) {
                bestT = tmin;
                bestIdx = i;
            }
        }
    }
    return bestIdx;
}

// Picks a map event / door / spawn / point near the ray through the cursor, the way
// the Keklick editor does: closest to the ray line within a small world-space radius
// (and in front of the camera), so markers can be selected from any distance.
struct MapMarkerPick { int type = -1; int index = -1; }; // type: 0 event, 1 spawn, 2 point
MapMarkerPick PickMapMarkerAtScreen(const EditorState& st, float mouseX, float mouseY, int winW, int winH) {
    MapMarkerPick res;
    float ro[3], rd[3];
    ScreenRay(st, mouseX, mouseY, winW, winH, ro, rd);
    auto tryMarker = [&](float px, float py, float pz, float radius, int type, int idx, float& bestScore) {
        float vx = px - ro[0], vy = py - ro[1], vz = pz - ro[2];
        float t = vx * rd[0] + vy * rd[1] + vz * rd[2];
        if (t <= 0.1f) return;
        float qx = vx - t * rd[0], qy = vy - t * rd[1], qz = vz - t * rd[2];
        float off = std::sqrt(qx * qx + qy * qy + qz * qz);
        float lim = std::max(radius, 0.04f * t + radius * 0.5f);
        if (off < lim) {
            float score = off / lim;
            if (score < bestScore) {
                bestScore = score;
                res.type = type;
                res.index = idx;
            }
        }
    };
    float bestScore = 1.0f;
    for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
        const auto& ev = st.mapEvents[ei];
        if (!ev.hasPos) continue;
        bool isDoor = (ev.kind == "door");
        if ((isDoor && !st.showDoors) || (!isDoor && !st.showEvents)) continue;
        tryMarker(ev.x, 0.5f, ev.z, isDoor ? 0.6f : 0.5f, 0, ei, bestScore);
    }
    if (st.showSpawns) {
        for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
            const auto& sp = st.mapSpawns[si];
            tryMarker(sp.x, 0.7f, sp.z, 0.55f, 1, si, bestScore);
        }
    }
    if (st.showMapPoints) {
        for (int pi = 0; pi < (int)st.mapPoints.size(); ++pi) {
            const auto& mp = st.mapPoints[pi];
            tryMarker(mp.x, 0.2f, mp.z, 0.35f, 2, pi, bestScore);
        }
    }
    return res;
}

bool ProjectWorldToScreen(const EditorState& st, float wx, float wy, float wz, int winW, int winH, float& sx, float& sy) {
    float dx = wx - st.camPos[0];
    float dy = wy - st.camPos[1];
    float dz = wz - st.camPos[2];
    float cy = std::cos(st.camYaw), syaw = std::sin(st.camYaw);
    float cp = std::cos(st.camPitch), sp = std::sin(st.camPitch);
    // Rotate by -camYaw around Y
    float x1 = dx * cy - dz * syaw;
    float z1 = dx * syaw + dz * cy;
    // Rotate by -camPitch around X
    float y2 = dy * cp + z1 * sp;
    float z2 = -dy * sp + z1 * cp;
    if (z2 >= -0.05f) return false;
    float aspect = (float)winW / (float)winH;
    float tanHalf = std::tan(st.camFov * 3.14159265f / 360.0f);
    float ndcX = x1 / (-z2 * aspect * tanHalf);
    float ndcY = y2 / (-z2 * tanHalf);
    sx = (ndcX + 1.0f) * 0.5f * (float)winW;
    sy = (1.0f - ndcY) * 0.5f * (float)winH;
    return true;
}

float ProjectGizmoDragDelta(const EditorState& st, int axis, const float origin[3],
                            float dx, float dy, float sens, int winW, int winH) {
    float sx0 = 0.0f, sy0 = 0.0f, sx1 = 0.0f, sy1 = 0.0f;
    float tip[3] = {
        origin[0] + (axis == 0 ? 1.0f : 0.0f),
        origin[1] + (axis == 1 ? 1.0f : 0.0f),
        origin[2] + (axis == 2 ? 1.0f : 0.0f),
    };
    if (ProjectWorldToScreen(st, origin[0], origin[1], origin[2], winW, winH, sx0, sy0) &&
        ProjectWorldToScreen(st, tip[0], tip[1], tip[2], winW, winH, sx1, sy1)) {
        float ax = sx1 - sx0, ay = sy1 - sy0;
        float alen = std::hypot(ax, ay);
        if (alen > 1e-3f) {
            return ((dx * ax + dy * ay) / alen) * sens;
        }
    }
    return (axis == 1) ? (-dy * sens) : (dx * sens);
}

float DistPointToSeg2D(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float len2 = vx * vx + vy * vy;
    if (len2 < 1e-4f) return std::hypot(px - ax, py - ay);
    float t = std::clamp(((px - ax) * vx + (py - ay) * vy) / len2, 0.0f, 1.0f);
    return std::hypot(px - (ax + t * vx), py - (ay + t * vy));
}

int PickGizmoAxis(const EditorState& st, float mx, float my, int winW, int winH) {
    float gpx = 0.0f, gpy = 0.0f, gpz = 0.0f;
    if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
        const auto& obj = st.objects[st.selectedIdx];
        gpx = obj.pos[0]; gpy = obj.pos[1]; gpz = obj.pos[2];
    } else if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
        const auto& wi = st.worldInstances[st.selectedWorldIdx];
        gpx = (wi.minB[0] + wi.maxB[0]) * 0.5f;
        gpy = (wi.minB[1] + wi.maxB[1]) * 0.5f;
        gpz = (wi.minB[2] + wi.maxB[2]) * 0.5f;
    } else {
        return -1;
    }
    float ox, oy;
    if (!ProjectWorldToScreen(st, gpx, gpy, gpz, winW, winH, ox, oy)) return -1;
    const float dirs[3][3] = { {1.82f, 0, 0}, {0, 1.82f, 0}, {0, 0, 1.82f} };
    int best = -1;
    float bestD = 18.0f;
    for (int a = 0; a < 3; ++a) {
        float tx, ty;
        if (!ProjectWorldToScreen(st, gpx + dirs[a][0], gpy + dirs[a][1], gpz + dirs[a][2], winW, winH, tx, ty)) continue;
        float d = DistPointToSeg2D(mx, my, ox, oy, tx, ty);
        if (d < bestD) { bestD = d; best = a; }
    }
    return best;
}

// Screen-space constant gizmo drawn on top of everything (depth test off).
// Called at the very end of Draw3DGridAndScene so chunks, models and weather
// can never cover the arrows.
void DrawEditorGizmo(const EditorState& st) {
    float ox = 0.0f, oy = 0.0f, oz = 0.0f;
    bool have = false;
    if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
        const auto& obj = st.objects[st.selectedIdx];
        ox = obj.pos[0]; oy = obj.pos[1]; oz = obj.pos[2];
        have = true;
    } else if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
        const auto& wi = st.worldInstances[st.selectedWorldIdx];
        ox = (wi.minB[0] + wi.maxB[0]) * 0.5f;
        oy = (wi.minB[1] + wi.maxB[1]) * 0.5f;
        oz = (wi.minB[2] + wi.maxB[2]) * 0.5f;
        have = true;
    }
    if (!have) return;

    glPushAttrib(GL_DEPTH_BUFFER_BIT | GL_ENABLE_BIT | GL_LINE_BIT | GL_CURRENT_BIT | GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_CULL_FACE);
    glDisable(GL_FOG);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);

    const float axLen = 1.4f;
    const float coneLen = 0.42f;
    const float coneRad = 0.16f;
    auto axisColor = [&](int axis, float& r, float& g, float& b) {
        if (st.activeGizmoAxis == axis) { r = 1.0f; g = 1.0f; b = 0.35f; return; }
        if (axis == 0) { r = 1.0f; g = 0.22f; b = 0.22f; }
        else if (axis == 1) { r = 0.22f; g = 1.0f; b = 0.22f; }
        else { r = 0.25f; g = 0.55f; b = 1.0f; }
    };
    auto drawCone = [&](float bx, float by, float bz, int axis, float r, float g, float b) {
        float tx = bx + (axis == 0 ? coneLen : 0.0f);
        float ty = by + (axis == 1 ? coneLen : 0.0f);
        float tz = bz + (axis == 2 ? coneLen : 0.0f);
        const int segs = 16;
        glColor3f(r, g, b);
        glBegin(GL_TRIANGLE_FAN);
        glVertex3f(tx, ty, tz);
        for (int k = 0; k <= segs; ++k) {
            float ang = (float)k * 6.2831853f / (float)segs;
            float ca = std::cos(ang) * coneRad, sa = std::sin(ang) * coneRad;
            if (axis == 0)      glVertex3f(bx, by + ca, bz + sa);
            else if (axis == 1) glVertex3f(bx + ca, by, bz + sa);
            else                glVertex3f(bx + ca, by + sa, bz);
        }
        glEnd();
        glBegin(GL_TRIANGLE_FAN);
        glVertex3f(bx, by, bz);
        for (int k = segs; k >= 0; --k) {
            float ang = (float)k * 6.2831853f / (float)segs;
            float ca = std::cos(ang) * coneRad, sa = std::sin(ang) * coneRad;
            if (axis == 0)      glVertex3f(bx, by + ca, bz + sa);
            else if (axis == 1) glVertex3f(bx + ca, by, bz + sa);
            else                glVertex3f(bx + ca, by + sa, bz);
        }
        glEnd();
    };
    auto drawCube = [&](float cx, float cy, float cz, float e, float r, float g, float b) {
        glColor3f(r, g, b);
        glBegin(GL_QUADS);
        glVertex3f(cx - e, cy - e, cz - e); glVertex3f(cx + e, cy - e, cz - e); glVertex3f(cx + e, cy + e, cz - e); glVertex3f(cx - e, cy + e, cz - e);
        glVertex3f(cx - e, cy - e, cz + e); glVertex3f(cx + e, cy - e, cz + e); glVertex3f(cx + e, cy + e, cz + e); glVertex3f(cx - e, cy + e, cz + e);
        glVertex3f(cx - e, cy - e, cz - e); glVertex3f(cx - e, cy + e, cz - e); glVertex3f(cx - e, cy + e, cz + e); glVertex3f(cx - e, cy - e, cz + e);
        glVertex3f(cx + e, cy - e, cz - e); glVertex3f(cx + e, cy + e, cz - e); glVertex3f(cx + e, cy + e, cz + e); glVertex3f(cx + e, cy - e, cz + e);
        glVertex3f(cx - e, cy + e, cz - e); glVertex3f(cx + e, cy + e, cz - e); glVertex3f(cx + e, cy + e, cz + e); glVertex3f(cx - e, cy + e, cz + e);
        glVertex3f(cx - e, cy - e, cz - e); glVertex3f(cx + e, cy - e, cz - e); glVertex3f(cx + e, cy - e, cz + e); glVertex3f(cx - e, cy - e, cz + e);
        glEnd();
    };

    if (st.gizmo == GizmoMode::Rotate) {
        const int segs = 32;
        const float r = 1.25f;
        glLineWidth(3.0f);
        float cr, cg, cb;
        axisColor(0, cr, cg, cb); glColor3f(cr, cg, cb);
        glBegin(GL_LINE_LOOP);
        for (int k = 0; k < segs; ++k) { float a = k * 6.2831853f / segs; glVertex3f(ox, oy + std::cos(a) * r, oz + std::sin(a) * r); }
        glEnd();
        axisColor(1, cr, cg, cb); glColor3f(cr, cg, cb);
        glBegin(GL_LINE_LOOP);
        for (int k = 0; k < segs; ++k) { float a = k * 6.2831853f / segs; glVertex3f(ox + std::cos(a) * r, oy, oz + std::sin(a) * r); }
        glEnd();
        axisColor(2, cr, cg, cb); glColor3f(cr, cg, cb);
        glBegin(GL_LINE_LOOP);
        for (int k = 0; k < segs; ++k) { float a = k * 6.2831853f / segs; glVertex3f(ox + std::cos(a) * r, oy + std::sin(a) * r, oz); }
        glEnd();
    } else {
        glLineWidth(4.0f);
        glBegin(GL_LINES);
        for (int a = 0; a < 3; ++a) {
            float cr, cg, cb;
            axisColor(a, cr, cg, cb);
            glColor3f(cr, cg, cb);
            glVertex3f(ox, oy, oz);
            glVertex3f(ox + (a == 0 ? axLen : 0.0f), oy + (a == 1 ? axLen : 0.0f), oz + (a == 2 ? axLen : 0.0f));
        }
        glEnd();
        for (int a = 0; a < 3; ++a) {
            float cr, cg, cb;
            axisColor(a, cr, cg, cb);
            float bx = ox + (a == 0 ? axLen : 0.0f);
            float by = oy + (a == 1 ? axLen : 0.0f);
            float bz = oz + (a == 2 ? axLen : 0.0f);
            if (st.gizmo == GizmoMode::Scale) drawCube(bx, by, bz, 0.10f, cr, cg, cb);
            else drawCone(bx, by, bz, a, cr, cg, cb);
        }
        if (st.gizmo == GizmoMode::Move) {
            glLineWidth(2.5f);
            glColor3f(1.0f, 0.85f, 0.15f);
            glBegin(GL_LINE_LOOP);
            glVertex3f(ox + 0.15f, oy + 0.02f, oz + 0.15f);
            glVertex3f(ox + 0.50f, oy + 0.02f, oz + 0.15f);
            glVertex3f(ox + 0.50f, oy + 0.02f, oz + 0.50f);
            glVertex3f(ox + 0.15f, oy + 0.02f, oz + 0.50f);
            glEnd();
        }
    }
    drawCube(ox, oy, oz, 0.07f, 0.95f, 0.95f, 0.95f);
    glPopAttrib();
}

void Draw3DGridAndScene(const EditorState& st, int vpX, int vpY, int vpW, int vpH) {
    if (vpW <= 0 || vpH <= 0) return;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);

    glViewport(vpX, vpY, vpW, vpH);
    glScissor(vpX, vpY, vpW, vpH);
    glEnable(GL_SCISSOR_TEST);
    glClearColor(0.09f, 0.10f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    float aspect = (float)vpW / (float)vpH;
    float fovY = st.camFov;
    float zNear = 0.1f, zFar = 500.0f;
    float fH = std::tan(fovY * 3.14159265f / 360.0f) * zNear;
    float fW = fH * aspect;
    glFrustum(-fW, fW, -fH, fH, zNear, zFar);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glRotatef(-st.camPitch * 57.29578f, 1.0f, 0.0f, 0.0f);
    glRotatef(-st.camYaw * 57.29578f, 0.0f, 1.0f, 0.0f);
    glTranslatef(-st.camPos[0], -st.camPos[1], -st.camPos[2]);

    if (st.showGround) {
        static GLuint roadTex = 0;
        static bool roadSearched = false;
        if (!roadSearched) {
            roadSearched = true;
            GLuint atlas = GetOrLoadTIMByName(const_cast<EditorState&>(st), "THR0001F", 4);
            if (atlas != 0) {
                std::vector<u32> full(256 * 256);
                glBindTexture(GL_TEXTURE_2D, atlas);
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, full.data());
                std::vector<u32> tile(32 * 32);
                for (int y = 0; y < 32; ++y) {
                    for (int x = 0; x < 32; ++x) {
                        tile[y * 32 + x] = full[(32 + y) * 256 + (160 + x)];
                    }
                }
                glGenTextures(1, &roadTex);
                glBindTexture(GL_TEXTURE_2D, roadTex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, tile.data());
            }
        }
        if (roadTex != 0) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, roadTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glColor3f(0.45f, 0.45f, 0.45f);
        } else {
            glColor3f(0.18f, 0.19f, 0.21f);
        }
        glBegin(GL_QUADS);
        glTexCoord2f(0.0f, 0.0f);     glVertex3f(-400.0f, -0.05f, -400.0f);
        glTexCoord2f(160.0f, 0.0f);   glVertex3f( 400.0f, -0.05f, -400.0f);
        glTexCoord2f(160.0f, 160.0f); glVertex3f( 400.0f, -0.05f,  400.0f);
        glTexCoord2f(0.0f, 160.0f);   glVertex3f(-400.0f, -0.05f,  400.0f);
        glEnd();
        glDisable(GL_TEXTURE_2D);
    }

    if (st.showGrid) {
        glBegin(GL_LINES);
        const int half = 20;
        for (int i = -half; i <= half; ++i) {
            if (i == 0) continue;
            float alpha = (i % 4 == 0) ? 0.35f : 0.15f;
            glColor4f(0.6f, 0.6f, 0.65f, alpha);
            glVertex3f((float)i, 0.0f, (float)-half);
            glVertex3f((float)i, 0.0f, (float)half);
            glVertex3f((float)-half, 0.0f, (float)i);
            glVertex3f((float)half, 0.0f, (float)i);
        }
        glColor3f(0.9f, 0.25f, 0.25f);
        glVertex3f((float)-half, 0.002f, 0.0f);
        glVertex3f((float)half, 0.002f, 0.0f);
        glColor3f(0.25f, 0.45f, 0.95f);
        glVertex3f(0.0f, 0.002f, (float)-half);
        glVertex3f(0.0f, 0.002f, (float)half);
        glEnd();
    }

    if (st.weatherFog) {
        glEnable(GL_FOG);
        glFogi(GL_FOG_MODE, GL_LINEAR);
        GLfloat fCol[4] = {st.fogColor[0], st.fogColor[1], st.fogColor[2], 1.0f};
        glFogfv(GL_FOG_COLOR, fCol);
        glFogf(GL_FOG_START, st.fogStart);
        glFogf(GL_FOG_END, st.fogEnd);
    } else {
        glDisable(GL_FOG);
    }

    // Two-sided directional shade for the unlit PSX geometry.
    auto faceShade = [](float ax, float ay, float az, float bx, float by, float bz, float cx, float cy, float cz) -> float {
        float ux = bx - ax, uy = by - ay, uz = bz - az;
        float vx = cx - ax, vy = cy - ay, vz = cz - az;
        float nx = uy * vz - uz * vy;
        float ny = uz * vx - ux * vz;
        float nz = ux * vy - uy * vx;
        float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nl < 1e-5f) return 1.0f;
        const float lx = 0.36f, ly = 0.82f, lz = 0.44f;
        float d = std::fabs((nx * lx + ny * ly + nz * lz) / nl);
        return 0.62f + 0.38f * d;
    };

    // Draw loaded .PLM/.LM mesh
    if (!st.loadedMeshTris.empty()) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, 0.1f);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        std::vector<std::pair<size_t, size_t>> hiddenRanges;
        for (const auto& o : st.objects) {
            if (o.kind != "hidden") continue;
            for (const auto& wi : st.worldInstances) {
                if (wi.name == o.id) { hiddenRanges.push_back({wi.vStart, wi.vEnd}); break; }
            }
        }
        auto vertHidden = [&](u32 vi) {
            for (const auto& r : hiddenRanges) if (vi >= r.first && vi < r.second) return true;
            return false;
        };
        GLuint curTex = (GLuint)-1;
        bool curTextured = false;
        for (const auto& t : st.loadedMeshTris) {
            if (!hiddenRanges.empty() && vertHidden(t.i0)) continue;
            if (t.texId != curTex) {
                curTex = t.texId;
                if (curTex != 0) {
                    glEnable(GL_TEXTURE_2D);
                    glBindTexture(GL_TEXTURE_2D, curTex);
                    curTextured = true;
                } else {
                    glDisable(GL_TEXTURE_2D);
                    curTextured = false;
                }
            }
            const auto& a = st.loadedMeshVerts[t.i0];
            const auto& b = st.loadedMeshVerts[t.i1];
            const auto& c = st.loadedMeshVerts[t.i2];
            float sh = faceShade(a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
            if (curTextured) glColor3f(sh, sh, sh);
            else glColor3f(0.28f * sh, 0.30f * sh, 0.33f * sh);
            glBegin(GL_TRIANGLES);
            glTexCoord2f(t.u0, t.v0); glVertex3f(a.x, a.y, a.z);
            glTexCoord2f(t.u1, t.v1); glVertex3f(b.x, b.y, b.z);
            glTexCoord2f(t.u2, t.v2); glVertex3f(c.x, c.y, c.z);
            glEnd();
        }
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);

        if (st.showWireframe || st.part == PartMode::Edges) {
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            glColor3f(0.45f, 0.92f, 1.0f);
            glBegin(GL_TRIANGLES);
            for (const auto& t : st.loadedMeshTris) {
                const auto& a = st.loadedMeshVerts[t.i0];
                const auto& b = st.loadedMeshVerts[t.i1];
                const auto& c = st.loadedMeshVerts[t.i2];
                glVertex3f(a.x, a.y, a.z);
                glVertex3f(b.x, b.y, b.z);
                glVertex3f(c.x, c.y, c.z);
            }
            glEnd();
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }

        // Selected vertices / faces highlight (Points and Faces part modes).
        if (st.part == PartMode::Points && !st.loadedMeshVerts.empty()) {
            glDisable(GL_TEXTURE_2D);
            glPointSize(4.0f);
            glColor3f(1.0f, 0.85f, 0.25f);
            glBegin(GL_POINTS);
            for (const auto& v : st.loadedMeshVerts) glVertex3f(v.x, v.y, v.z);
            glEnd();
            if (st.selectedVertIdx >= 0 && st.selectedVertIdx < (int)st.loadedMeshVerts.size()) {
                const auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
                glPointSize(9.0f);
                glColor3f(1.0f, 0.2f, 0.2f);
                glBegin(GL_POINTS);
                glVertex3f(sv.x, sv.y, sv.z);
                glEnd();
            }
            glPointSize(1.0f);
        }
        if (st.part == PartMode::Faces) {
            std::vector<int> faces = SelectedFaceIndices(st);
            if (!faces.empty()) {
                glDisable(GL_TEXTURE_2D);
                glDisable(GL_DEPTH_TEST);
                glColor3f(1.0f, 0.85f, 0.15f);
                glBegin(GL_LINES);
                for (int fi : faces) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    const auto& ft = st.loadedMeshTris[fi];
                    const auto& a = st.loadedMeshVerts[ft.i0];
                    const auto& b = st.loadedMeshVerts[ft.i1];
                    const auto& c = st.loadedMeshVerts[ft.i2];
                    glVertex3f(a.x, a.y, a.z); glVertex3f(b.x, b.y, b.z);
                    glVertex3f(b.x, b.y, b.z); glVertex3f(c.x, c.y, c.z);
                    glVertex3f(c.x, c.y, c.z); glVertex3f(a.x, a.y, a.z);
                }
                glEnd();
                glEnable(GL_DEPTH_TEST);
            }
        }
    } else if (!st.loadedMeshVerts.empty()) {
        glPointSize(3.0f);
        glColor3f(0.35f, 0.90f, 1.0f);
        glBegin(GL_POINTS);
        for (const auto& v : st.loadedMeshVerts) {
            glVertex3f(v.x, v.y, v.z);
        }
        glEnd();
    }

    // Draw IPD collision overlay (orange walls + 0.5m band, green floor markers)
    if (st.showCollision) {
        if (!st.colWalls.empty()) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glColor4f(0.95f, 0.50f, 0.12f, 0.25f);
            glBegin(GL_QUADS);
            for (const auto& w : st.colWalls) {
                glVertex3f(w.x0, w.y0, w.z0);
                glVertex3f(w.x1, w.y1, w.z1);
                glVertex3f(w.x1, w.y1 + 0.5f, w.z1);
                glVertex3f(w.x0, w.y0 + 0.5f, w.z0);
            }
            glEnd();
            glColor3f(1.0f, 0.55f, 0.10f);
            glBegin(GL_LINES);
            for (const auto& w : st.colWalls) {
                glVertex3f(w.x0, w.y0 + 0.02f, w.z0);
                glVertex3f(w.x1, w.y1 + 0.02f, w.z1);
                glVertex3f(w.x0, w.y0 + 0.5f, w.z0);
                glVertex3f(w.x1, w.y1 + 0.5f, w.z1);
            }
            glEnd();
            glDisable(GL_BLEND);
        }
        if (!st.colFloors.empty()) {
            glColor3f(0.20f, 0.90f, 0.35f);
            glBegin(GL_LINES);
            for (const auto& fl : st.colFloors) {
                float r = 0.25f;
                glVertex3f(fl.x - r, fl.y + 0.03f, fl.z);
                glVertex3f(fl.x + r, fl.y + 0.03f, fl.z);
                glVertex3f(fl.x, fl.y + 0.03f, fl.z - r);
                glVertex3f(fl.x, fl.y + 0.03f, fl.z + r);
            }
            glEnd();
        }
    }

    // Draw IPD tree canopies (Gfx_BillboardDraw sprites from BG_ETC.TIM).
    DrawLeafBillboards(st);

    // Draw camera zones (vc_road_data.h) in blue (selected in yellow)
    if (st.showCameras && !st.camZones.empty()) {
        for (int i = 0; i < (int)st.camZones.size(); ++i) {
            const auto& z = st.camZones[i];
            bool sel = (i == st.selectedCamZone);
            float y = 0.15f;
            glColor3f(sel ? 1.0f : 0.25f, sel ? 0.90f : 0.60f, sel ? 0.20f : 1.0f);
            glBegin(GL_LINE_LOOP);
            glVertex3f(z.swMinX, y, -z.swMinZ);
            glVertex3f(z.swMaxX, y, -z.swMinZ);
            glVertex3f(z.swMaxX, y, -z.swMaxZ);
            glVertex3f(z.swMinX, y, -z.swMaxZ);
            glEnd();
            if (sel) {
                glColor3f(1.0f, 0.95f, 0.4f);
                glBegin(GL_LINE_LOOP);
                glVertex3f(z.rdMinX, y + 0.1f, -z.rdMinZ);
                glVertex3f(z.rdMaxX, y + 0.1f, -z.rdMinZ);
                glVertex3f(z.rdMaxX, y + 0.1f, -z.rdMaxZ);
                glVertex3f(z.rdMinX, y + 0.1f, -z.rdMaxZ);
                glEnd();
            }
        }
    }

    for (int i = 0; i < (int)st.objects.size(); ++i) {
        const auto& obj = st.objects[i];
        if (!obj.visible) continue;
        if (st.activeRoomFilter >= 0 && obj.roomIdx != st.activeRoomFilter) continue;
        bool sel = (i == st.selectedIdx) || (std::find(st.multiSelected.begin(), st.multiSelected.end(), i) != st.multiSelected.end());

        glPushMatrix();
        glTranslatef(obj.pos[0], obj.pos[1], obj.pos[2]);
        glRotatef(obj.rot[1], 0.0f, 1.0f, 0.0f);
        glScalef(obj.scale[0], obj.scale[1], obj.scale[2]);

        // If this object is a character matching our loaded Model Viewer character, render its rest-pose mesh in-world
        // (so the Model Viewer's animation playback doesn't animate the map's spawn markers).
        if (!obj.chara.empty() && st.mvIsChara && st.mvRestChara == obj.chara && !st.mvRestTris.empty()) {
            // Spawn markers carry a 0.8 x 1.8 x 0.8 marker-box scale; the runtime
            // ignores it and spawns the chara at 1.0, so draw the mesh unscaled.
            bool spawnUnscale = (obj.kind == "spawn");
            if (spawnUnscale) {
                glPushMatrix();
                glScalef(1.0f / std::max(1e-4f, obj.scale[0]),
                         1.0f / std::max(1e-4f, obj.scale[1]),
                         1.0f / std::max(1e-4f, obj.scale[2]));
            }
            glEnable(GL_ALPHA_TEST);
            glAlphaFunc(GL_GREATER, 0.1f);
            GLuint curT = (GLuint)-1;
            for (const auto& mt : st.mvRestTris) {
                if (mt.texId != curT) {
                    curT = mt.texId;
                    if (curT != 0) { glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, curT); glColor3f(1,1,1); }
                    else { glDisable(GL_TEXTURE_2D); glColor3f(0.8f,0.8f,0.85f); }
                }
                const auto& a = st.mvRestVerts[mt.i0];
                const auto& b = st.mvRestVerts[mt.i1];
                const auto& c = st.mvRestVerts[mt.i2];
                glBegin(GL_TRIANGLES);
                glTexCoord2f(mt.u0, mt.v0); glVertex3f(a.x, a.y, a.z);
                glTexCoord2f(mt.u1, mt.v1); glVertex3f(b.x, b.y, b.z);
                glTexCoord2f(mt.u2, mt.v2); glVertex3f(c.x, c.y, c.z);
                glEnd();
            }
            glDisable(GL_TEXTURE_2D);
            glDisable(GL_ALPHA_TEST);
            if (spawnUnscale) glPopMatrix();
        }

        bool drewRealMesh = false;
        const char* pickupModel = (obj.kind == "pickup") ? PickupWorldModelName(obj.item) : nullptr;
        std::string meshKey = (obj.kind == "pickup" && pickupModel) ? std::string(pickupModel) : obj.id;
        if ((obj.kind == "model" || obj.kind == "mesh" || (obj.kind == "pickup" && pickupModel)) && !meshKey.empty()) {
            auto cmIt = st.modelMeshCache.find(meshKey);
            if (cmIt == st.modelMeshCache.end() && !st.modelMeshTried.count(meshKey)) {
                EnsureModelMeshCached(const_cast<EditorState&>(st), meshKey);
                cmIt = st.modelMeshCache.find(meshKey);
            }
            if (cmIt != st.modelMeshCache.end() && !cmIt->second.tris.empty()) {
                drewRealMesh = true;
                bool pickupUnscale = (obj.kind == "pickup");
                if (pickupUnscale) {
                    glPushMatrix();
                    glScalef(1.0f / std::max(1e-4f, obj.scale[0]),
                             1.0f / std::max(1e-4f, obj.scale[1]),
                             1.0f / std::max(1e-4f, obj.scale[2]));
                }
                glEnable(GL_ALPHA_TEST);
                glAlphaFunc(GL_GREATER, 0.1f);
                GLuint curT = (GLuint)-1;
                bool textured = false;
                for (const auto& mt : cmIt->second.tris) {
                    if (mt.texId != curT) {
                        curT = mt.texId;
                        if (curT != 0) { glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, curT); textured = true; }
                        else { glDisable(GL_TEXTURE_2D); textured = false; }
                    }
                    const auto& a = cmIt->second.verts[mt.i0];
                    const auto& b = cmIt->second.verts[mt.i1];
                    const auto& c = cmIt->second.verts[mt.i2];
                    float sh = faceShade(a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
                    if (textured) glColor3f(sh, sh, sh);
                    else glColor3f(0.28f * sh, 0.30f * sh, 0.33f * sh);
                    glBegin(GL_TRIANGLES);
                    glTexCoord2f(mt.u0, mt.v0); glVertex3f(a.x, a.y, a.z);
                    glTexCoord2f(mt.u1, mt.v1); glVertex3f(b.x, b.y, b.z);
                    glTexCoord2f(mt.u2, mt.v2); glVertex3f(c.x, c.y, c.z);
                    glEnd();
                }
                glDisable(GL_TEXTURE_2D);
                glDisable(GL_ALPHA_TEST);
                if (pickupUnscale) glPopMatrix();
            }
        }

        if (!drewRealMesh || sel) {
            if (sel) glColor3f(1.0f, 0.85f, 0.2f);
            else if (obj.kind == "floor") glColor3f(0.2f, 0.85f, 0.35f);
            else if (obj.kind == "wall") glColor3f(0.95f, 0.55f, 0.15f);
            else if (obj.kind == "camera") glColor3f(0.3f, 0.65f, 1.0f);
            else if (obj.kind == "door") glColor3f(1.0f, 0.55f, 0.1f);
            else if (obj.kind == "pickup") glColor3f(0.85f, 0.45f, 1.0f);
            else glColor3f(0.8f, 0.8f, 0.85f);

            float s = 0.5f;
            glBegin(GL_LINE_LOOP);
            glVertex3f(-s, 0, -s); glVertex3f(s, 0, -s); glVertex3f(s, 0, s); glVertex3f(-s, 0, s);
            glEnd();
            glBegin(GL_LINE_LOOP);
            glVertex3f(-s, 1, -s); glVertex3f(s, 1, -s); glVertex3f(s, 1, s); glVertex3f(-s, 1, s);
            glEnd();
            glBegin(GL_LINES);
            glVertex3f(-s, 0, -s); glVertex3f(-s, 1, -s);
            glVertex3f(s, 0, -s);  glVertex3f(s, 1, -s);
            glVertex3f(s, 0, s);   glVertex3f(s, 1, s);
            glVertex3f(-s, 0, s);  glVertex3f(-s, 1, s);
            glEnd();
        }

        glPopMatrix();
    }

    // --- map markers (events, doors, spawns, points), modelled on the game's own trigger shapes ---
    // Event trigger geometry follows events_main.c (Event_CollideObbCheck / Event_CollideFacingCheck /
    // TriggerType_TouchAabb). Editor space is PSX with z negated, so Y angles flip sign.
    auto markerLine = [](float x0, float y0, float z0, float x1, float y1, float z1) {
        glBegin(GL_LINES);
        glVertex3f(x0, y0, z0);
        glVertex3f(x1, y1, z1);
        glEnd();
    };
    auto markerBox = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        float lx = std::min(x0, x1), hx = std::max(x0, x1);
        float ly = std::min(y0, y1), hy = std::max(y0, y1);
        float lz = std::min(z0, z1), hz = std::max(z0, z1);
        glBegin(GL_LINES);
        glVertex3f(lx, ly, lz); glVertex3f(hx, ly, lz);
        glVertex3f(hx, ly, lz); glVertex3f(hx, ly, hz);
        glVertex3f(hx, ly, hz); glVertex3f(lx, ly, hz);
        glVertex3f(lx, ly, hz); glVertex3f(lx, ly, lz);
        glVertex3f(lx, hy, lz); glVertex3f(hx, hy, lz);
        glVertex3f(hx, hy, lz); glVertex3f(hx, hy, hz);
        glVertex3f(hx, hy, hz); glVertex3f(lx, hy, hz);
        glVertex3f(lx, hy, hz); glVertex3f(lx, hy, lz);
        glVertex3f(lx, ly, lz); glVertex3f(lx, hy, lz);
        glVertex3f(hx, ly, lz); glVertex3f(hx, hy, lz);
        glVertex3f(hx, ly, hz); glVertex3f(hx, hy, hz);
        glVertex3f(lx, ly, hz); glVertex3f(lx, hy, hz);
        glEnd();
    };
    auto markerCross = [&](float cx, float cy, float cz, float s) {
        glBegin(GL_LINES);
        glVertex3f(cx - s, cy, cz); glVertex3f(cx + s, cy, cz);
        glVertex3f(cx, cy - s, cz); glVertex3f(cx, cy + s, cz);
        glVertex3f(cx, cy, cz - s); glVertex3f(cx, cy, cz + s);
        glEnd();
    };
    auto markerCircleXZ = [&](float cx, float cy, float cz, float r, int segs) {
        glBegin(GL_LINE_LOOP);
        for (int k = 0; k < segs; ++k) {
            float a = k * 6.2831853f / (float)segs;
            glVertex3f(cx + std::cos(a) * r, cy, cz + std::sin(a) * r);
        }
        glEnd();
    };

    glDisable(GL_TEXTURE_2D);
    glDisable(GL_FOG);
    glDisable(GL_BLEND);

    if (st.showSpawns && !st.mapSpawns.empty()) {
        for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
            const auto& sp = st.mapSpawns[si];
            bool sel = (si == st.selectedSpawnIdx);
            if (sel) glColor3f(1.0f, 1.0f, 1.0f);
            else if (sp.group < 0) glColor3f(1.0f, 0.3f, 0.3f);
            else glColor3f(1.0f, 0.5f, 0.75f);
            float rad = sp.rotDeg * 3.14159265f / 180.0f;
            float y = 0.05f;
            glLineWidth(sel ? 3.0f : 2.0f);
            markerCircleXZ(sp.x, y, sp.z, 0.5f, 20);
            markerLine(sp.x, y, sp.z, sp.x + std::sin(rad) * 0.9f, y, sp.z - std::cos(rad) * 0.9f);
            glLineWidth(1.5f);
            markerLine(sp.x, y, sp.z, sp.x, y + 1.6f, sp.z);
        }
    }

    if (st.showMapPoints && !st.mapPoints.empty()) {
        for (int pi = 0; pi < (int)st.mapPoints.size(); ++pi) {
            const auto& mp = st.mapPoints[pi];
            bool sel = (pi == st.selectedPointIdx);
            if (sel) glColor3f(1.0f, 1.0f, 1.0f);
            else glColor3f(0.55f, 0.85f, 1.0f);
            float a = mp.param0 * 6.2831853f / 256.0f;
            float y = 0.05f;
            glLineWidth(sel ? 3.0f : 1.5f);
            markerCircleXZ(mp.x, y, mp.z, 0.2f, 12);
            float tx = mp.x + std::sin(a) * 0.9f;
            float tz = mp.z - std::cos(a) * 0.9f;
            markerLine(mp.x, y, mp.z, tx, y, tz);
            markerLine(tx, y, tz, mp.x + std::sin(a + 0.35f) * 0.65f, y, mp.z - std::cos(a + 0.35f) * 0.65f);
            markerLine(tx, y, tz, mp.x + std::sin(a - 0.35f) * 0.65f, y, mp.z - std::cos(a - 0.35f) * 0.65f);
        }
    }

    if (!st.mapEvents.empty()) {
        for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
            const auto& ev = st.mapEvents[ei];
            if (!ev.hasPos) continue;
            bool isDoor = (ev.kind == "door");
            if (isDoor && !st.showDoors) continue;
            if (!isDoor && !st.showEvents) continue;
            bool sel = (ei == st.selectedEventIdx);
            float r, g, b;
            if (sel) { r = 1.0f; g = 1.0f; b = 1.0f; }
            else if (isDoor) { r = 1.0f; g = 0.55f; b = 0.1f; }
            else if (ev.kind == "item") { r = 1.0f; g = 0.85f; b = 0.2f; }
            else if (ev.handler.find("Cutscene") != std::string::npos) { r = 1.0f; g = 0.4f; b = 0.9f; }
            else if (ev.kind == "message") { r = 0.4f; g = 0.9f; b = 1.0f; }
            else if (ev.kind == "fmv") { r = 1.0f; g = 0.5f; b = 0.5f; }
            else if (ev.sysState.find("EventSetFlag") != std::string::npos) { r = 0.6f; g = 1.0f; b = 0.6f; }
            else if (ev.sysState.find("PlaySound") != std::string::npos) { r = 0.5f; g = 0.7f; b = 1.0f; }
            else if (!ev.handler.empty()) { r = 0.7f; g = 0.5f; b = 1.0f; }
            else { r = 0.85f; g = 0.85f; b = 0.85f; }
            glColor3f(r, g, b);
            glLineWidth(sel ? 3.0f : 1.5f);
            float x = ev.x, z = ev.z, y = 0.05f;
            const EditorState::MapPoint2d* pt = (ev.poi >= 0 && ev.poi < (int)st.mapPoints.size()) ? &st.mapPoints[ev.poi] : nullptr;
            int p0 = pt ? pt->param0 : 0;
            int p1 = pt ? pt->param1 : 0;
            float a = p0 * 6.2831853f / 256.0f;
            switch (ev.triggerKind) {
                case 1: { // TouchAabb: box of param0/4 x param1/4 metres, 1 m tall
                    float hx = p0 * 0.25f, hz = p1 * 0.25f;
                    markerBox(x - hx, y, z - hz, x + hx, y + 1.0f, z + hz);
                    break;
                }
                case 2: // TouchFacing: 0.8 m reach circle
                    markerCircleXZ(x, y, z, 0.8f, 24);
                    break;
                case 3: { // TouchObbFacing: oriented segment of param1/16 m half-length, 1 m tall
                    float h = p1 / 16.0f;
                    float ca = std::cos(a), sa = std::sin(a);
                    float ax0 = x + ca * h, az0 = z + sa * h;
                    float ax1 = x - ca * h, az1 = z - sa * h;
                    markerLine(ax0, y, az0, ax1, y, az1);
                    markerLine(ax0, y + 1.0f, az0, ax1, y + 1.0f, az1);
                    markerLine(ax0, y, az0, ax0, y + 1.0f, az0);
                    markerLine(ax1, y, az1, ax1, y + 1.0f, az1);
                    break;
                }
                case 4: { // TouchObb: oriented box, param1/16 m half-width, 4 m deep
                    float hw = p1 / 16.0f;
                    float ca = std::cos(a), sa = std::sin(a);
                    float sx = ca, sz = sa;           // side direction (editor space)
                    float fx = sa, fz = -ca;          // forward direction (editor space)
                    float c0x = x + sx * hw, c0z = z + sz * hw;
                    float c1x = x - sx * hw, c1z = z - sz * hw;
                    float c2x = c1x + fx * 4.0f, c2z = c1z + fz * 4.0f;
                    float c3x = c0x + fx * 4.0f, c3z = c0z + fz * 4.0f;
                    markerLine(c0x, y, c0z, c1x, y, c1z);
                    markerLine(c1x, y, c1z, c2x, y, c2z);
                    markerLine(c2x, y, c2z, c3x, y, c3z);
                    markerLine(c3x, y, c3z, c0x, y, c0z);
                    break;
                }
                default: { // TriggerType_None: cross at the point, stem up 1.2 m
                    markerCross(x, y + 0.1f, z, 0.3f);
                    markerLine(x, y, z, x, y + 1.2f, z);
                    break;
                }
            }
        }
        glLineWidth(1.0f);
    }

    // Draw EVERY map's WorldObjectInit / WorldObjectNoRotInit / WorldObject_Init /
    // WorldObject_PosePositionInit / WorldObject_PlacementInit (bloodied books, blood splatters,
    // notes, health drinks, ammo boxes, keys, etc.) parsed directly from src/maps/<map>/*.c
    if (st.showWorldObjects) {
        struct MapWorldObj { std::string model; float x, y, z, ry; };
        static std::string s_cachedWoMap;
        static std::vector<MapWorldObj> s_cachedWo;
        if (s_cachedWoMap != st.currentMap) {
            s_cachedWoMap = st.currentMap;
            s_cachedWo.clear();
            std::vector<fs::path> mapDirs = {
                fs::path("src") / "maps" / st.currentMap,
                fs::path("..") / ".." / "src" / "maps" / st.currentMap,
                fs::path("..") / "src" / "maps" / st.currentMap,
            };
            if (char* base = SDL_GetBasePath()) {
                mapDirs.push_back(fs::path(base) / ".." / ".." / "src" / "maps" / st.currentMap);
                SDL_free(base);
            }
            std::vector<fs::path> mapFiles;
            for (const auto& dir : mapDirs) {
                std::error_code ec;
                if (!fs::exists(dir, ec)) continue;
                for (const auto& e : fs::directory_iterator(dir, ec)) {
                    if (e.is_regular_file(ec) && e.path().extension() == ".c") mapFiles.push_back(e.path());
                }
                if (!mapFiles.empty()) break;
            }
            for (const auto& mf : mapFiles) {
                FILE* f = std::fopen(mf.string().c_str(), "rb");
                if (!f) continue;
                char buf[512];
                while (std::fgets(buf, sizeof(buf), f)) {
                    std::string line(buf);
                    size_t callPos = std::string::npos;
                    bool hasRot = false;
                    for (const char* tok : { "WorldObjectInit(", "WorldObject_Init(", "WorldObject_PosePositionInit(",
                                             "WorldObject_PoseInit(", "WorldObjectPoseInit(", "WorldObjectNoRotInit(",
                                             "WorldObject_PlacementInit(", "WorldObjectNoRotSet(" }) {
                        size_t p = line.find(tok);
                        if (p == std::string::npos) continue;
                        if (callPos == std::string::npos || p < callPos) {
                            callPos = p;
                            hasRot = (std::strstr(tok, "NoRot") == nullptr && std::strstr(tok, "Placement") == nullptr &&
                                      std::strstr(tok, "PosePosition") == nullptr);
                        }
                    }
                    if (callPos == std::string::npos) continue;
                    size_t q0 = line.find('"');
                    size_t q1 = (q0 != std::string::npos) ? line.find('"', q0 + 1) : std::string::npos;
                    std::string mname;
                    size_t afterName = std::string::npos;
                    if (q0 != std::string::npos && q1 != std::string::npos) {
                        mname = line.substr(q0 + 1, q1 - q0 - 1);
                        afterName = q1 + 1;
                    } else {
                        // D_800A99E4[n]: the common pickup model table (PAD_NEAR, AIDKIT_N, DRINK_NE, ...)
                        size_t dpos = line.find("D_800A99E4[");
                        if (dpos == std::string::npos) continue;
                        int idx = 0;
                        if (std::sscanf(line.c_str() + dpos + 11, "%d", &idx) != 1) continue;
                        static const char* kCommonModels[8] = { nullptr, "PAD_NEAR", "AIDKIT_N", "DRINK_NE",
                                                                "AMPULE_N", "BULLET_N", "SHELL_NE", "SHOT_NEA" };
                        if (idx < 0 || idx >= 8 || !kCommonModels[idx]) continue;
                        mname = kCommonModels[idx];
                        size_t cb = line.find(']', dpos);
                        if (cb == std::string::npos) continue;
                        afterName = cb + 1;
                    }
                    size_t comma = line.find(',', afterName);
                    if (comma == std::string::npos) continue;
                    std::string nums = line.substr(comma + 1);
                    for (char& ch : nums) if (ch == 'f' || ch == 'F') ch = ' ';
                    float x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0;
                    if (hasRot) {
                        if (std::sscanf(nums.c_str(), "%f , %f , %f , %f , %f , %f", &x, &y, &z, &rx, &ry, &rz) >= 3)
                            s_cachedWo.push_back({ mname, x, -y, -z, ry });
                    } else {
                        if (std::sscanf(nums.c_str(), "%f , %f , %f", &x, &y, &z) >= 3)
                            s_cachedWo.push_back({ mname, x, -y, -z, 0.0f });
                    }
                }
                std::fclose(f);
            }
        }
        for (const auto& wo : s_cachedWo) {
            auto cmIt = st.modelMeshCache.find(wo.model);
            if (cmIt == st.modelMeshCache.end() && !st.modelMeshTried.count(wo.model)) {
                EnsureModelMeshCached(const_cast<EditorState&>(st), wo.model);
                cmIt = st.modelMeshCache.find(wo.model);
            }
            if (cmIt == st.modelMeshCache.end() || cmIt->second.tris.empty()) continue;
            glPushMatrix();
            glTranslatef(wo.x, wo.y, wo.z);
            // PSX Y rotation turns +z toward +x; the editor negates z, which flips the sign.
            if (wo.ry != 0.0f) glRotatef(-wo.ry, 0.0f, 1.0f, 0.0f);
            glEnable(GL_ALPHA_TEST);
            glAlphaFunc(GL_GREATER, 0.1f);
            glColor3f(1.0f, 1.0f, 1.0f);
            GLuint curTex = (GLuint)-1;
            for (const auto& t : cmIt->second.tris) {
                if (t.texId != curTex) {
                    curTex = t.texId;
                    if (curTex != 0) {
                        glEnable(GL_TEXTURE_2D);
                        glBindTexture(GL_TEXTURE_2D, curTex);
                    } else {
                        glDisable(GL_TEXTURE_2D);
                    }
                }
                const auto& va = cmIt->second.verts[t.i0];
                const auto& vb = cmIt->second.verts[t.i1];
                const auto& vc = cmIt->second.verts[t.i2];
                glBegin(GL_TRIANGLES);
                glTexCoord2f(t.u0, t.v0); glVertex3f(va.x, va.y, va.z);
                glTexCoord2f(t.u1, t.v1); glVertex3f(vb.x, vb.y, vb.z);
                glTexCoord2f(t.u2, t.v2); glVertex3f(vc.x, vc.y, vc.z);
                glEnd();
            }
            glDisable(GL_ALPHA_TEST);
            glDisable(GL_TEXTURE_2D);
            glPopMatrix();
        }
    }

    if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
        const auto& wi = st.worldInstances[st.selectedWorldIdx];
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(0.30f, 0.78f, 1.0f, 0.18f);
        glBegin(GL_QUADS);
        glVertex3f(wi.minB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.minB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.maxB[1], wi.minB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.minB[0], wi.minB[1], wi.maxB[2]); glVertex3f(wi.maxB[0], wi.minB[1], wi.maxB[2]);
        glVertex3f(wi.maxB[0], wi.maxB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.maxB[2]);
        glVertex3f(wi.minB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.minB[0], wi.minB[1], wi.maxB[2]);
        glVertex3f(wi.minB[0], wi.maxB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.minB[1], wi.maxB[2]);
        glVertex3f(wi.maxB[0], wi.maxB[1], wi.maxB[2]); glVertex3f(wi.maxB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.minB[0], wi.maxB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.maxB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.maxB[2]);
        glEnd();
        glDisable(GL_BLEND);
        glColor3f(0.45f, 0.88f, 1.0f);
        glBegin(GL_LINE_LOOP);
        glVertex3f(wi.minB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.minB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.minB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.minB[1], wi.maxB[2]);
        glEnd();
        glBegin(GL_LINE_LOOP);
        glVertex3f(wi.minB[0], wi.maxB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.maxB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.maxB[2]);
        glEnd();
        glBegin(GL_LINES);
        glVertex3f(wi.minB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.minB[1], wi.minB[2]); glVertex3f(wi.maxB[0], wi.maxB[1], wi.minB[2]);
        glVertex3f(wi.maxB[0], wi.minB[1], wi.maxB[2]); glVertex3f(wi.maxB[0], wi.maxB[1], wi.maxB[2]);
        glVertex3f(wi.minB[0], wi.minB[1], wi.maxB[2]); glVertex3f(wi.minB[0], wi.maxB[1], wi.maxB[2]);
        glEnd();
    }

    if (st.weatherMode == 1 || st.weatherMode == 2) {
        bool isRain = (st.weatherMode == 1);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_FOG);
        glColor4f(isRain ? 0.65f : 0.95f, isRain ? 0.78f : 0.97f, 1.0f, isRain ? 0.45f : 0.85f);
        glBegin(isRain ? GL_LINES : GL_POINTS);
        for (int p = 0; p < 180; ++p) {
            float fx = std::fmod((float)(p * 37 % 100) * 0.24f - 12.0f + st.camPos[0], 24.0f);
            float fz = std::fmod((float)(p * 73 % 100) * 0.24f - 12.0f + st.camPos[2], 24.0f);
            float spd = isRain ? 18.0f : 2.5f;
            float fy = 12.0f - std::fmod(st.weatherTime * spd + (float)(p * 19 % 100) * 0.14f, 14.0f) + st.camPos[1] - 4.0f;
            if (isRain) {
                glVertex3f(st.camPos[0] + fx * 0.8f - 8.0f, fy, st.camPos[2] + fz * 0.8f - 8.0f);
                glVertex3f(st.camPos[0] + fx * 0.8f - 8.0f, fy - 0.55f, st.camPos[2] + fz * 0.8f - 8.0f);
            } else {
                glVertex3f(st.camPos[0] + fx * 0.8f - 8.0f, fy, st.camPos[2] + fz * 0.8f - 8.0f);
            }
        }
        glEnd();
    }

    glDisable(GL_FOG);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();

    // Gizmo last, in its own attribute block: always on top of the scene.
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glFrustum(-fW, fW, -fH, fH, zNear, zFar);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glRotatef(-st.camPitch * 57.29578f, 1.0f, 0.0f, 0.0f);
    glRotatef(-st.camYaw * 57.29578f, 0.0f, 1.0f, 0.0f);
    glTranslatef(-st.camPos[0], -st.camPos[1], -st.camPos[2]);
    DrawEditorGizmo(st);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

void DrawCamZonePiP(const EditorState& st, int winW, int winH) {
    if (!st.showCamPiP || st.camPiPRect.z <= 16.0f || st.camPiPRect.w <= 16.0f) return;
    bool modCam = (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size() &&
                   st.objects[st.selectedIdx].kind == "camera");
    if (!modCam && (st.selectedCamZone < 0 || st.selectedCamZone >= (int)st.camZones.size())) return;
    int vx = (int)st.camPiPRect.x;
    int vy = winH - (int)(st.camPiPRect.y + st.camPiPRect.w);
    int vw = (int)st.camPiPRect.z;
    int vh = (int)st.camPiPRect.w;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);
    glViewport(vx, vy, vw, vh);
    glScissor(vx, vy, vw, vh);
    glClearColor(0.06f, 0.08f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    float aspect = (float)vw / (float)vh;
    float zNear = 0.2f, zFar = 200.0f;
    float fH = std::tan(st.camFov * 3.14159265f / 360.0f) * zNear;
    float fW = fH * aspect;
    glFrustum(-fW, fW, -fH, fH, zNear, zFar);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    if (modCam) {
        // Preview from the mod camera's own pose (eye height 1.6 m).
        const auto& co = st.objects[st.selectedIdx];
        glRotatef(-co.rot[0], 1.0f, 0.0f, 0.0f);
        glRotatef(-co.rot[1], 0.0f, 1.0f, 0.0f);
        glTranslatef(-co.pos[0], -(co.pos[1] + 1.6f), -co.pos[2]);
    } else {
        const auto& z = st.camZones[st.selectedCamZone];
        float cx = (z.swMinX + z.swMaxX) * 0.5f;
        float cz = (z.swMinZ + z.swMaxZ) * 0.5f;
        glRotatef(25.0f, 1.0f, 0.0f, 0.0f);
        glTranslatef(-cx, -4.5f, -(cz + 8.0f));
    }

    if (!st.loadedMeshTris.empty()) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, 0.1f);
        GLuint curT = (GLuint)-1;
        for (const auto& t : st.loadedMeshTris) {
            if (t.texId != curT) {
                curT = t.texId;
                if (curT != 0) { glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, curT); glColor3f(1,1,1); }
                else { glDisable(GL_TEXTURE_2D); glColor3f(0.55f,0.60f,0.65f); }
            }
            const auto& a = st.loadedMeshVerts[t.i0];
            const auto& b = st.loadedMeshVerts[t.i1];
            const auto& c = st.loadedMeshVerts[t.i2];
            glBegin(GL_TRIANGLES);
            glTexCoord2f(t.u0, t.v0); glVertex3f(a.x, a.y, a.z);
            glTexCoord2f(t.u1, t.v1); glVertex3f(b.x, b.y, b.z);
            glTexCoord2f(t.u2, t.v2); glVertex3f(c.x, c.y, c.z);
            glEnd();
        }
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
    }

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

} // namespace

extern "C" int MapEditorPC_SpawnStatePresets(const char* charaName, int* values, const char** labels, int maxCount) {
    if (!charaName || !values || !labels || maxCount <= 0) return 0;
    const SpawnStateInfo* si = FindSpawnStateInfo(charaName);
    if (!si || !si->entries) return 0;
    int n = (si->count < maxCount) ? si->count : maxCount;
    for (int i = 0; i < n; ++i) {
        values[i] = si->entries[i].value;
        labels[i] = si->entries[i].label;
    }
    return n;
}

extern "C" const char* MapEditorPC_SpawnStateNote(const char* charaName) {
    if (!charaName) return nullptr;
    const SpawnStateInfo* si = FindSpawnStateInfo(charaName);
    return si ? si->note : nullptr;
}

void ConsolePrint(EditorState& st, const std::string& line) {
    st.consoleLog.push_back(line);
    if (st.consoleLog.size() > 200) st.consoleLog.erase(st.consoleLog.begin());
}

void ExecuteEditorCommand(EditorState& st, const std::string& line) {
    std::vector<std::string> tok;
    {
        std::string cur;
        for (char c : line) {
            if (c == ' ' || c == '\t') {
                if (!cur.empty()) { tok.push_back(cur); cur.clear(); }
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) tok.push_back(cur);
    }
    if (tok.empty()) return;
    std::string cmd = tok[0];
    ConsolePrint(st, "> " + line);

    if (cmd == "help") {
        ConsolePrint(st, "commands: save, undo, redo, list, select <text>, selectall, clear, move <dx> <dy> <dz>, rotate <deg>, scale <f>, delete, place <kind> [id], model <name>, mesh <name>, cam <x> <y> <z>, goto <x> <z>, map <name>, mod <id>, newmesh <name>, savemesh, floor <x> <z> <sx> <sz>, wall <x> <z> <sx> <sz>");
    } else if (cmd == "save") {
        if (st.openModMesh >= 0) SaveOpenModMesh(st);
        SaveModObjects(st);
        ConsolePrint(st, "saved");
    } else if (cmd == "undo") {
        DoUndo(st);
    } else if (cmd == "redo") {
        DoRedo(st);
    } else if (cmd == "clear") {
        st.consoleLog.clear();
    } else if (cmd == "list") {
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            const auto& o = st.objects[i];
            char buf[256];
            std::snprintf(buf, sizeof(buf), "%d: %s [%s] (%.2f, %.2f, %.2f)", i, o.id.c_str(), o.kind.c_str(), o.pos[0], o.pos[1], o.pos[2]);
            ConsolePrint(st, buf);
        }
        ConsolePrint(st, std::to_string(st.objects.size()) + " object(s)");
    } else if (cmd == "selectall") {
        st.multiSelected.clear();
        for (int i = 0; i < (int)st.objects.size(); ++i) st.multiSelected.push_back(i);
        st.selectedIdx = -1;
        ConsolePrint(st, "selected all");
    } else if (cmd == "select" && tok.size() >= 2) {
        int found = -1;
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            if (st.objects[i].id.find(tok[1]) != std::string::npos) { found = i; break; }
        }
        if (found >= 0) {
            st.selectedIdx = found;
            st.multiSelected.clear();
            ConsolePrint(st, "selected " + st.objects[found].id);
        } else {
            ConsolePrint(st, "not found: " + tok[1]);
        }
    } else if (cmd == "move" && tok.size() >= 4) {
        float dx = (float)std::atof(tok[1].c_str()), dy = (float)std::atof(tok[2].c_str()), dz = (float)std::atof(tok[3].c_str());
        std::vector<int> idx = SelectedObjectIndices(st);
        if (!idx.empty()) {
            PushUndo(st);
            for (int i : idx) { st.objects[i].pos[0] += dx; st.objects[i].pos[1] += dy; st.objects[i].pos[2] += dz; }
            st.unsaved = true;
            ConsolePrint(st, "moved " + std::to_string(idx.size()));
        } else {
            ConsolePrint(st, "nothing selected");
        }
    } else if (cmd == "rotate" && tok.size() >= 2) {
        float deg = (float)std::atof(tok[1].c_str());
        std::vector<int> idx = SelectedObjectIndices(st);
        if (!idx.empty()) {
            PushUndo(st);
            for (int i : idx) st.objects[i].rot[1] += deg;
            st.unsaved = true;
            ConsolePrint(st, "rotated");
        } else {
            ConsolePrint(st, "nothing selected");
        }
    } else if (cmd == "scale" && tok.size() >= 2) {
        float f = (float)std::atof(tok[1].c_str());
        std::vector<int> idx = SelectedObjectIndices(st);
        if (!idx.empty()) {
            PushUndo(st);
            for (int i : idx) { st.objects[i].scale[0] *= f; st.objects[i].scale[1] *= f; st.objects[i].scale[2] *= f; }
            st.unsaved = true;
            ConsolePrint(st, "scaled");
        } else {
            ConsolePrint(st, "nothing selected");
        }
    } else if (cmd == "delete") {
        std::vector<int> idx = SelectedObjectIndices(st);
        if (!idx.empty()) {
            PushUndo(st);
            std::sort(idx.begin(), idx.end(), std::greater<int>());
            for (int i : idx) if (i >= 0 && i < (int)st.objects.size()) st.objects.erase(st.objects.begin() + i);
            st.selectedIdx = -1;
            st.multiSelected.clear();
            st.unsaved = true;
            ConsolePrint(st, "deleted");
        } else {
            ConsolePrint(st, "nothing selected");
        }
    } else if (cmd == "place" && tok.size() >= 2) {
        EditorObject o;
        o.kind = tok[1];
        o.id = tok.size() >= 3 ? tok[2] : (tok[1] + "_" + std::to_string(st.objects.size() + 1));
        o.pos[0] = st.camPos[0]; o.pos[1] = 0.0f; o.pos[2] = st.camPos[2];
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        ConsolePrint(st, "placed " + o.id + " [" + o.kind + "]");
    } else if (cmd == "model" && tok.size() >= 2) {
        EditorObject o;
        o.kind = "model";
        o.id = tok[1];
        o.pos[0] = st.camPos[0]; o.pos[2] = st.camPos[2];
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        ConsolePrint(st, "placed model " + o.id);
    } else if (cmd == "mesh" && tok.size() >= 2) {
        EditorObject o;
        o.kind = "mesh";
        o.id = tok[1];
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        ConsolePrint(st, "placed mesh " + o.id);
    } else if (cmd == "cam" && tok.size() >= 4) {
        st.camPos[0] = (float)std::atof(tok[1].c_str());
        st.camPos[1] = (float)std::atof(tok[2].c_str());
        st.camPos[2] = (float)std::atof(tok[3].c_str());
    } else if (cmd == "goto" && tok.size() >= 3) {
        st.camPos[0] = (float)std::atof(tok[1].c_str());
        st.camPos[1] = 4.0f;
        st.camPos[2] = (float)std::atof(tok[2].c_str());
    } else if (cmd == "map" && tok.size() >= 2) {
        st.currentMap = tok[1];
        st.pendingLoadMap = tok[1];
        st.pendingLoadFrames = 2;
        ConsolePrint(st, "loading map " + tok[1]);
    } else if (cmd == "mod" && tok.size() >= 2) {
        st.currentMod = tok[1];
        LoadModObjects(st);
        LoadLuaScript(st);
        ScanModMeshes(st);
        st.openModMesh = -1;
        ConsolePrint(st, "mod " + tok[1]);
    } else if (cmd == "newmesh" && tok.size() >= 2) {
        EditorState::ModMesh m;
        m.name = tok[1];
        SaveModMesh(st, m);
        ScanModMeshes(st);
        for (int i = 0; i < (int)st.modMeshes.size(); ++i) {
            if (st.modMeshes[i].name == tok[1]) {
                st.loadedMeshVerts.clear();
                st.loadedMeshTris.clear();
                st.loadedMeshName = tok[1];
                st.openModMesh = i;
                break;
            }
        }
        ConsolePrint(st, "new mesh " + tok[1]);
    } else if (cmd == "savemesh") {
        if (SaveOpenModMesh(st)) ConsolePrint(st, "saved mesh");
        else ConsolePrint(st, "no mod mesh open");
    } else if (cmd == "floor" && tok.size() >= 5) {
        EditorObject o;
        o.kind = "floor";
        o.id = "floor_" + std::to_string(st.objects.size() + 1);
        o.pos[0] = (float)std::atof(tok[1].c_str());
        o.pos[1] = -0.1f;
        o.pos[2] = (float)std::atof(tok[2].c_str());
        o.scale[0] = (float)std::atof(tok[3].c_str());
        o.scale[1] = 0.1f;
        o.scale[2] = (float)std::atof(tok[4].c_str());
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        ConsolePrint(st, "placed " + o.id);
    } else if (cmd == "wall" && tok.size() >= 5) {
        EditorObject o;
        o.kind = "wall";
        o.id = "wall_" + std::to_string(st.objects.size() + 1);
        o.pos[0] = (float)std::atof(tok[1].c_str());
        o.pos[1] = 0.0f;
        o.pos[2] = (float)std::atof(tok[2].c_str());
        o.scale[0] = (float)std::atof(tok[3].c_str());
        o.scale[1] = 2.5f;
        o.scale[2] = (float)std::atof(tok[4].c_str());
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        ConsolePrint(st, "placed " + o.id);
    } else {
        ConsolePrint(st, "unknown command: " + cmd + " (try help)");
    }
}

// Mesh operations shared by the MCP server (and scriptable from outside).
std::string DoMeshOp(EditorState& st, const std::string& op) {
    std::vector<int> faces = SelectedFaceIndices(st);
    if (op == "flip") {
        if (faces.empty()) return "no face selected";
        PushUndo(st);
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            auto& tr = st.loadedMeshTris[fi];
            std::swap(tr.i1, tr.i2); std::swap(tr.u1, tr.u2); std::swap(tr.v1, tr.v2);
        }
        st.unsaved = true;
        return "flipped " + std::to_string(faces.size()) + " face(s)";
    }
    if (op == "delete") {
        if (faces.empty()) return "no face selected";
        PushUndo(st);
        std::sort(faces.begin(), faces.end(), std::greater<int>());
        for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris.erase(st.loadedMeshTris.begin() + fi);
        st.selectedTriIdx = -1;
        st.selectedFaces.clear();
        st.unsaved = true;
        return "deleted " + std::to_string(faces.size()) + " face(s)";
    }
    if (op == "duplicate") {
        if (faces.empty()) return "no face selected";
        PushUndo(st);
        std::vector<int> copies;
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            st.loadedMeshTris.push_back(st.loadedMeshTris[fi]);
            copies.push_back((int)st.loadedMeshTris.size() - 1);
        }
        st.selectedFaces = copies;
        if (!copies.empty()) st.selectedTriIdx = copies.back();
        st.unsaved = true;
        return "duplicated " + std::to_string(copies.size()) + " face(s)";
    }
    if (op == "mirror_x" || op == "mirror_y" || op == "mirror_z") {
        int axis = op == "mirror_x" ? 0 : (op == "mirror_y" ? 1 : 2);
        PushUndo(st);
        for (auto& v : st.loadedMeshVerts) {
            if (axis == 0) v.x = -v.x;
            else if (axis == 1) v.y = -v.y;
            else v.z = -v.z;
        }
        for (auto& t : st.loadedMeshTris) { std::swap(t.i1, t.i2); std::swap(t.u1, t.u2); std::swap(t.v1, t.v2); }
        st.unsaved = true;
        return "mirrored mesh on " + op;
    }
    if (op == "subdivide") {
        if (faces.empty()) return "no face selected";
        PushUndo(st);
        int done = 0;
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            EditorState::MeshTri orig = st.loadedMeshTris[fi];
            const auto a = st.loadedMeshVerts[orig.i0];
            const auto b = st.loadedMeshVerts[orig.i1];
            const auto c = st.loadedMeshVerts[orig.i2];
            u32 base = (u32)st.loadedMeshVerts.size();
            st.loadedMeshVerts.push_back({(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f});
            st.loadedMeshVerts.push_back({(b.x + c.x) * 0.5f, (b.y + c.y) * 0.5f, (b.z + c.z) * 0.5f});
            st.loadedMeshVerts.push_back({(c.x + a.x) * 0.5f, (c.y + a.y) * 0.5f, (c.z + a.z) * 0.5f});
            float abu = (orig.u0 + orig.u1) * 0.5f, abv = (orig.v0 + orig.v1) * 0.5f;
            float bcu = (orig.u1 + orig.u2) * 0.5f, bcv = (orig.v1 + orig.v2) * 0.5f;
            float cau = (orig.u2 + orig.u0) * 0.5f, cav = (orig.v2 + orig.v0) * 0.5f;
            st.loadedMeshTris[fi] = {orig.i0, base + 0, base + 2, orig.u0, orig.v0, abu, abv, cau, cav, orig.texId};
            st.loadedMeshTris.push_back({base + 0, orig.i1, base + 1, abu, abv, orig.u1, orig.v1, bcu, bcv, orig.texId});
            st.loadedMeshTris.push_back({base + 2, base + 1, orig.i2, cau, cav, bcu, bcv, orig.u2, orig.v2, orig.texId});
            st.loadedMeshTris.push_back({base + 0, base + 1, base + 2, abu, abv, bcu, bcv, cau, cav, orig.texId});
            done++;
        }
        st.unsaved = true;
        return "subdivided " + std::to_string(done) + " face(s)";
    }
    if (op == "weld") {
        if (st.loadedMeshVerts.size() > 20000) return "mesh too large for weld";
        PushUndo(st);
        const float tol = 0.001f;
        std::vector<int> remap(st.loadedMeshVerts.size(), -1);
        std::vector<EditorState::MeshVert> out;
        for (size_t i = 0; i < st.loadedMeshVerts.size(); ++i) {
            int found = -1;
            for (size_t j = 0; j < out.size(); ++j) {
                float dx = out[j].x - st.loadedMeshVerts[i].x;
                float dy = out[j].y - st.loadedMeshVerts[i].y;
                float dz = out[j].z - st.loadedMeshVerts[i].z;
                if (dx * dx + dy * dy + dz * dz <= tol * tol) { found = (int)j; break; }
            }
            if (found < 0) { found = (int)out.size(); out.push_back(st.loadedMeshVerts[i]); }
            remap[i] = found;
        }
        std::vector<EditorState::MeshTri> tris;
        for (auto t : st.loadedMeshTris) {
            t.i0 = (u32)remap[t.i0]; t.i1 = (u32)remap[t.i1]; t.i2 = (u32)remap[t.i2];
            if (t.i0 == t.i1 || t.i1 == t.i2 || t.i0 == t.i2) continue;
            tris.push_back(t);
        }
        int merged = (int)st.loadedMeshVerts.size() - (int)out.size();
        st.loadedMeshVerts = out;
        st.loadedMeshTris = tris;
        st.selectedVertIdx = -1;
        st.selectedTriIdx = -1;
        st.selectedFaces.clear();
        st.unsaved = true;
        return "weld: merged " + std::to_string(merged) + " vertices";
    }
    if (op.rfind("uv_", 0) == 0) {
        if (st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return "no face selected";
        PushUndo(st);
        auto& tri = st.loadedMeshTris[st.selectedTriIdx];
        if (op == "uv_fit") {
            tri.u0 = 0.0f; tri.v0 = 0.0f; tri.u1 = 1.0f; tri.v1 = 0.0f; tri.u2 = 1.0f; tri.v2 = 1.0f;
        } else if (op == "uv_turn") {
            float cu = (tri.u0 + tri.u1 + tri.u2) / 3.0f, cv = (tri.v0 + tri.v1 + tri.v2) / 3.0f;
            auto rot = [&](float& u, float& v) { float du = u - cu, dv = v - cv; u = cu - dv; v = cv + du; };
            rot(tri.u0, tri.v0); rot(tri.u1, tri.v1); rot(tri.u2, tri.v2);
        } else if (op == "uv_mirror_u") {
            tri.u0 = 1.0f - tri.u0; tri.u1 = 1.0f - tri.u1; tri.u2 = 1.0f - tri.u2;
        } else if (op == "uv_mirror_v") {
            tri.v0 = 1.0f - tri.v0; tri.v1 = 1.0f - tri.v1; tri.v2 = 1.0f - tri.v2;
        } else if (op == "uv_half" || op == "uv_double") {
            float f = (op == "uv_half") ? 0.5f : 2.0f;
            float cu = (tri.u0 + tri.u1 + tri.u2) / 3.0f, cv = (tri.v0 + tri.v1 + tri.v2) / 3.0f;
            tri.u0 = cu + (tri.u0 - cu) * f; tri.v0 = cv + (tri.v0 - cv) * f;
            tri.u1 = cu + (tri.u1 - cu) * f; tri.v1 = cv + (tri.v1 - cv) * f;
            tri.u2 = cu + (tri.u2 - cu) * f; tri.v2 = cv + (tri.v2 - cv) * f;
        } else {
            st.undoStack.pop_back();
            return "unknown uv op: " + op;
        }
        st.unsaved = true;
        return "uv " + op;
    }
    if (op == "select_all") {
        st.selectedFaces.clear();
        for (int i = 0; i < (int)st.loadedMeshTris.size(); ++i) st.selectedFaces.push_back(i);
        st.selectedTriIdx = st.selectedFaces.empty() ? -1 : 0;
        return "selected all " + std::to_string(st.selectedFaces.size()) + " face(s)";
    }
    if (op == "select_none") {
        st.selectedFaces.clear();
        st.selectedTriIdx = -1;
        return "selection cleared";
    }
    return "unknown mesh op: " + op;
}

#ifdef _WIN32
// --- Minimal MCP server (Streamable HTTP JSON-RPC 2.0) on 127.0.0.1:8765 ---

static SOCKET g_mcpListen = INVALID_SOCKET;
static bool g_mcpWsa = false;

static std::string McpGetStr(const std::string& body, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return "";
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos++;
    while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t' || body[pos] == '\n' || body[pos] == '\r')) pos++;
    if (pos >= body.size()) return "";
    if (body[pos] == '"') {
        pos++;
        std::string out;
        while (pos < body.size() && body[pos] != '"') {
            if (body[pos] == '\\' && pos + 1 < body.size()) { pos++; out += body[pos]; }
            else out += body[pos];
            pos++;
        }
        return out;
    }
    size_t end = body.find_first_of(",}\n\r ", pos);
    return body.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

static double McpGetNum(const std::string& body, const std::string& key, double def) {
    std::string v = McpGetStr(body, key);
    if (v.empty()) return def;
    return std::atof(v.c_str());
}

static bool McpHasKey(const std::string& body, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + needle.size());
    return pos != std::string::npos;
}

// Reads a 3-float value: either "key": [a, b, c], "key": "a,b,c", or the three
// separate keys xKey/yKey/zKey (e.g. rot_x/rot_y/rot_z). Returns true if any
// component was present; missing components keep the values already in out[].
static bool McpGetFloat3(const std::string& body, const char* key, const char* xKey, const char* yKey, const char* zKey, float out[3]) {
    bool any = false;
    if (McpHasKey(body, xKey)) { out[0] = (float)McpGetNum(body, xKey, out[0]); any = true; }
    if (McpHasKey(body, yKey)) { out[1] = (float)McpGetNum(body, yKey, out[1]); any = true; }
    if (McpHasKey(body, zKey)) { out[2] = (float)McpGetNum(body, zKey, out[2]); any = true; }
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = body.find(needle);
    if (pos != std::string::npos) {
        pos = body.find(':', pos + needle.size());
        if (pos != std::string::npos) {
            pos++;
            while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t')) pos++;
            if (pos < body.size() && (body[pos] == '[' || body[pos] == '"')) {
                char open = body[pos];
                size_t start = pos + 1;
                size_t end = body.find(open == '[' ? ']' : '"', start);
                if (end != std::string::npos) {
                    float a = out[0], b = out[1], c = out[2];
                    if (std::sscanf(body.substr(start, end - start).c_str(), "%f , %f , %f", &a, &b, &c) >= 1) {
                        out[0] = a; out[1] = b; out[2] = c;
                        any = true;
                    }
                }
            }
        }
    }
    return any;
}

static std::string McpGetId(const std::string& body) {
    size_t pos = body.find("\"id\"");
    if (pos == std::string::npos) return "";
    pos = body.find(':', pos + 4);
    if (pos == std::string::npos) return "";
    pos++;
    while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t' || body[pos] == '\n' || body[pos] == '\r')) pos++;
    if (pos >= body.size()) return "";
    if (body[pos] == '"') {
        size_t end = body.find('"', pos + 1);
        if (end == std::string::npos) return "";
        return body.substr(pos, end - pos + 1);
    }
    size_t end = body.find_first_of(",}\n\r ", pos);
    return body.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

static std::string McpArgsObject(const std::string& body) {
    size_t pos = body.find("\"arguments\"");
    if (pos == std::string::npos) return "";
    pos = body.find('{', pos);
    if (pos == std::string::npos) return "";
    int depth = 0;
    for (size_t i = pos; i < body.size(); ++i) {
        if (body[i] == '{') depth++;
        else if (body[i] == '}') {
            depth--;
            if (depth == 0) return body.substr(pos, i - pos + 1);
        }
    }
    return body.substr(pos);
}

static int McpFindObject(const EditorState& st, const std::string& id) {
    if (id.empty()) return -1;
    for (int i = 0; i < (int)st.objects.size(); ++i) {
        if (st.objects[i].id == id) return i;
    }
    return -1;
}

// 8-char model names stored in the map area's PLM/IPD LM headers: the names a
// runtime 'model' object id resolves against (Pc_StoryMod_DrawWorldObjects).
static std::string McpListModels(EditorState& st, const std::string& mapName, const std::string& filter, int limit) {
    std::string out;
    std::string prefix = GetMapIpdPrefix(mapName.empty() ? st.currentMap : mapName);
    std::string match = std::string("\\BG\\") + prefix;
    std::set<std::string> seen;
    int count = 0;
    if (limit <= 0) limit = 200;
    for (const auto& a : st.discAssets) {
        if (a.name.rfind(match, 0) != 0) continue;
        if (a.name.size() < 4) continue;
        std::string ext = a.name.substr(a.name.size() - 4);
        if (ext != ".PLM" && ext != ".IPD") continue;
        std::vector<u8> data;
        if (!ReadFileFromBin(a.fileIdx, data) || data.size() < 20) continue;
        size_t lmBase = 0;
        if (ext == ".IPD") {
            if (data[0] != 0x14) continue;
            lmBase = *(const u32*)(data.data() + 4);
        }
        if (lmBase + 20 > data.size()) continue;
        u8 mc = data[lmBase + 8];
        u32 mOff = (u32)lmBase + *(const u32*)(data.data() + lmBase + 12);
        for (u8 m = 0; m < mc && count < limit; ++m) {
            size_t mo = (size_t)mOff + (size_t)m * 16;
            if (mo + 8 > data.size()) break;
            char nm[9];
            std::memcpy(nm, data.data() + mo, 8);
            nm[8] = '\0';
            for (int k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
            if (nm[0] == '\0') continue;
            std::string name(nm);
            if (!filter.empty() && name.find(filter) == std::string::npos) continue;
            if (!seen.insert(name).second) continue;
            out += name;
            out += "\n";
            count++;
        }
    }
    if (out.empty()) out = "(no models)";
    return out;
}

static std::string McpToolCall(EditorState& st, const std::string& name, const std::string& args);

static bool McpGetFlag(const std::string& args, const char* key, bool def) {
    if (!McpHasKey(args, key)) return def;
    std::string v = McpGetStr(args, key);
    if (v == "true" || v == "yes") return true;
    if (v == "false" || v == "no") return false;
    return std::atof(v.c_str()) != 0.0;
}

static bool McpParseTriple(const std::string& args, const char* key, float out[3]) {
    if (!McpHasKey(args, key)) return false;
    std::string needle = std::string("\"") + key + "\"";
    size_t p = args.find(needle);
    p = args.find(':', p + needle.size());
    if (p == std::string::npos) return false;
    p++;
    while (p < args.size() && (args[p] == ' ' || args[p] == '\t')) p++;
    if (p >= args.size()) return false;
    if (args[p] == '[' || args[p] == '"') {
        char close = (args[p] == '[') ? ']' : '"';
        size_t end = args.find(close, p + 1);
        if (end == std::string::npos) return false;
        float a = out[0], b = out[1], c = out[2];
        if (std::sscanf(args.substr(p + 1, end - p - 1).c_str(), "%f , %f , %f", &a, &b, &c) >= 1) {
            out[0] = a; out[1] = b; out[2] = c;
            return true;
        }
    }
    return false;
}

static std::vector<int> McpResolveIds(EditorState& st, const std::string& args) {
    std::vector<int> idx;
    std::string id = McpGetStr(args, "id");
    std::string ids = McpGetStr(args, "ids");
    std::string list = !ids.empty() ? ids : id;
    if (!list.empty()) {
        size_t start = 0;
        while (start <= list.size()) {
            size_t end = list.find(',', start);
            std::string tok = (end == std::string::npos) ? list.substr(start) : list.substr(start, end - start);
            start = (end == std::string::npos) ? list.size() + 1 : end + 1;
            size_t b = tok.find_first_not_of(" \t");
            if (b == std::string::npos) continue;
            size_t e = tok.find_last_not_of(" \t");
            tok = tok.substr(b, e - b + 1);
            int fi = McpFindObject(st, tok);
            if (fi >= 0 && std::find(idx.begin(), idx.end(), fi) == idx.end()) idx.push_back(fi);
        }
        return idx;
    }
    return SelectedObjectIndices(st);
}

static std::string McpUniqueId(const EditorState& st, const std::string& base) {
    for (int n = 1; n < 100000; ++n) {
        std::string cand = base + "_" + std::to_string(n);
        bool taken = false;
        for (const auto& e : st.objects) if (e.id == cand) { taken = true; break; }
        if (!taken) return cand;
    }
    return base + "_x";
}

static std::string McpSanitizeName(const std::string& s) {
    std::string o;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') o += c;
        else o += '_';
    }
    return o.empty() ? "piece" : o;
}

static std::string McpLowerAlnum(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') o += (char)(c + 32);
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) o += c;
    }
    return o;
}

static void McpObjectBox(const EditorObject& o, float lo[3], float hi[3]) {
    lo[0] = o.pos[0] - 0.5f * std::fabs(o.scale[0]); hi[0] = o.pos[0] + 0.5f * std::fabs(o.scale[0]);
    lo[1] = o.pos[1]; hi[1] = o.pos[1] + std::fabs(o.scale[1]);
    lo[2] = o.pos[2] - 0.5f * std::fabs(o.scale[2]); hi[2] = o.pos[2] + 0.5f * std::fabs(o.scale[2]);
}

static const char* McpToolName(ToolKind t) {
    switch (t) {
    case ToolKind::None: return "none";
    case ToolKind::Quad: return "quad";
    case ToolKind::Box: return "box";
    case ToolKind::Plane: return "plane";
    case ToolKind::Stairs: return "stairs";
    case ToolKind::WallStrip: return "wallstrip";
    case ToolKind::Polygon: return "polygon";
    case ToolKind::Knife: return "knife";
    case ToolKind::Paint: return "paint";
    case ToolKind::Eyedropper: return "eyedropper";
    case ToolKind::ColFloor: return "colfloor";
    case ToolKind::ColRamp: return "colramp";
    case ToolKind::ColWall: return "colwall";
    case ToolKind::ColCorner: return "colcorner";
    case ToolKind::Model: return "model";
    case ToolKind::Event: return "event";
    case ToolKind::Room: return "room";
    case ToolKind::WeatherZone: return "weatherzone";
    case ToolKind::CameraZone: return "camerazone";
    case ToolKind::Measure: return "measure";
    }
    return "none";
}

static bool McpToolFromName(const std::string& raw, ToolKind& out) {
    std::string n = McpLowerAlnum(raw);
    if (n == "none" || n == "select") { out = ToolKind::None; return true; }
    if (n == "quad") { out = ToolKind::Quad; return true; }
    if (n == "box") { out = ToolKind::Box; return true; }
    if (n == "plane") { out = ToolKind::Plane; return true; }
    if (n == "stairs") { out = ToolKind::Stairs; return true; }
    if (n == "wallstrip" || n == "wall") { out = ToolKind::WallStrip; return true; }
    if (n == "polygon") { out = ToolKind::Polygon; return true; }
    if (n == "knife") { out = ToolKind::Knife; return true; }
    if (n == "paint") { out = ToolKind::Paint; return true; }
    if (n == "eyedropper") { out = ToolKind::Eyedropper; return true; }
    if (n == "colfloor" || n == "floor" || n == "collisionfloor") { out = ToolKind::ColFloor; return true; }
    if (n == "colramp" || n == "ramp" || n == "collisionramp") { out = ToolKind::ColRamp; return true; }
    if (n == "colwall" || n == "collisionwall") { out = ToolKind::ColWall; return true; }
    if (n == "colcorner" || n == "corner" || n == "collisioncorner") { out = ToolKind::ColCorner; return true; }
    if (n == "model") { out = ToolKind::Model; return true; }
    if (n == "event") { out = ToolKind::Event; return true; }
    if (n == "room") { out = ToolKind::Room; return true; }
    if (n == "weather" || n == "weatherzone") { out = ToolKind::WeatherZone; return true; }
    if (n == "camera" || n == "camerazone") { out = ToolKind::CameraZone; return true; }
    if (n == "measure") { out = ToolKind::Measure; return true; }
    return false;
}

static const char* McpGizmoName(GizmoMode g) {
    switch (g) {
    case GizmoMode::Select: return "select";
    case GizmoMode::Move: return "move";
    case GizmoMode::Rotate: return "rotate";
    case GizmoMode::Scale: return "scale";
    }
    return "select";
}

static const char* McpPartName(PartMode p) {
    switch (p) {
    case PartMode::Object: return "object";
    case PartMode::Points: return "points";
    case PartMode::Edges: return "edges";
    case PartMode::Faces: return "faces";
    }
    return "object";
}

static std::string McpInjectField(const std::string& args, const std::string& field) {
    size_t b = args.find('{');
    if (b == std::string::npos) return "{" + field + "}";
    return args.substr(0, b + 1) + field + args.substr(b + 1);
}

static std::string McpInjectKind(const std::string& args, const char* kind) {
    return McpInjectField(args, std::string("\"kind\":\"") + kind + "\",");
}

static std::string McpPlaceWithDefaults(EditorState& st, const std::string& args, const char* kind, float dsx, float dsy, float dsz, bool hasDefY, float defY) {
    std::string a = McpInjectKind(args, kind);
    if (!McpHasKey(args, "scale") && !McpHasKey(args, "scale_x") && !McpHasKey(args, "scale_y") && !McpHasKey(args, "scale_z")) {
        char sb[96];
        std::snprintf(sb, sizeof(sb), "\"scale\": [%.3f, %.3f, %.3f],", dsx, dsy, dsz);
        a = McpInjectField(a, sb);
    }
    if (hasDefY && !McpHasKey(args, "y")) {
        char yb[64];
        std::snprintf(yb, sizeof(yb), "\"y\": %.3f,", defY);
        a = McpInjectField(a, yb);
    }
    if (!McpHasKey(args, "room") && st.activeRoomFilter >= 0) {
        char rb[64];
        std::snprintf(rb, sizeof(rb), "\"room\": %d,", st.activeRoomFilter);
        a = McpInjectField(a, rb);
    }
    return McpToolCall(st, "place", a);
}

static int McpCollisionFromGeometry(EditorState& st, const std::vector<EditorState::MeshVert>& verts, const std::vector<EditorState::MeshTri>& tris, int maxFaces) {
    if (tris.empty() || maxFaces <= 0) return 0;
    size_t undoMark = st.undoStack.size();
    PushUndo(st);
    int created = 0;
    for (size_t fi = 0; fi < tris.size() && created < maxFaces; ++fi) {
        const auto& t = tris[fi];
        if (t.i0 >= verts.size() || t.i1 >= verts.size() || t.i2 >= verts.size()) continue;
        const auto& a = verts[t.i0];
        const auto& b = verts[t.i1];
        const auto& c = verts[t.i2];
        float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
        float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        float nx = uy * vz - uz * vy;
        float ny = uz * vx - ux * vz;
        float nz = ux * vy - uy * vx;
        float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nl < 1e-6f) continue;
        nx /= nl; ny /= nl; nz /= nl;
        float minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
        float minZ = std::min({a.z, b.z, c.z}), maxZ = std::max({a.z, b.z, c.z});
        float minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
        EditorObject o;
        if (std::fabs(ny) > 0.7f) {
            o.id = McpUniqueId(st, "floor");
            o.kind = "floor";
            o.pos[0] = (minX + maxX) * 0.5f;
            o.pos[1] = minY - 0.1f;
            o.pos[2] = (minZ + maxZ) * 0.5f;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = 0.1f;
            o.scale[2] = std::max(0.2f, maxZ - minZ);
        } else if (std::fabs(ny) > 0.2f) {
            float cx = (a.x + b.x + c.x) / 3.0f;
            float cy = (a.y + b.y + c.y) / 3.0f;
            float cz = (a.z + b.z + c.z) / 3.0f;
            o.id = McpUniqueId(st, "ramp");
            o.kind = "floor";
            o.pos[0] = cx;
            o.pos[1] = cy - 0.1f;
            o.pos[2] = cz;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = 0.1f;
            o.scale[2] = std::max(0.2f, maxZ - minZ);
            o.slope[0] = -nx / ny;
            o.slope[1] = -nz / ny;
        } else {
            o.id = McpUniqueId(st, "wall");
            o.kind = "wall";
            o.pos[0] = (minX + maxX) * 0.5f;
            o.pos[1] = minY;
            o.pos[2] = (minZ + maxZ) * 0.5f;
            o.scale[0] = std::max(0.2f, maxX - minX);
            o.scale[1] = std::max(0.2f, maxY - minY);
            o.scale[2] = std::max(0.2f, maxZ - minZ);
        }
        st.objects.push_back(o);
        created++;
    }
    if (created == 0) {
        if (st.undoStack.size() > undoMark) st.undoStack.pop_back();
        return 0;
    }
    st.unsaved = true;
    return created;
}

static std::string McpToolCall(EditorState& st, const std::string& name, const std::string& args) {
    std::string out;
    if (name == "get_scene" || name == "list_objects") {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "map=%s mod=%s objects=%zu selected=%d\n",
                      st.currentMap.c_str(), st.currentMod.c_str(), st.objects.size(), st.selectedIdx);
        out = buf;
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            const auto& o = st.objects[i];
            char line[512];
            std::snprintf(line, sizeof(line), "%d: %s [%s] pos=(%.2f, %.2f, %.2f) rot=(%.1f, %.1f, %.1f) scale=(%.2f, %.2f, %.2f)",
                          i, o.id.c_str(), o.kind.c_str(),
                          o.pos[0], o.pos[1], o.pos[2], o.rot[0], o.rot[1], o.rot[2],
                          o.scale[0], o.scale[1], o.scale[2]);
            out += line;
            if (!o.chara.empty()) out += " chara=" + o.chara;
            if (!o.item.empty()) out += " item=" + o.item;
            if (o.spawnState >= 0) out += " state=" + std::to_string(o.spawnState);
            if (!o.activation.empty() && o.activation != "enter") out += " activation=" + o.activation;
            if (o.once) out += " once";
            if (!o.flag.empty()) out += " flag=" + o.flag;
            if (!o.text.empty()) out += " text=\"" + o.text + "\"";
            if (!o.targetMap.empty()) out += " target_map=" + o.targetMap + " target_point=" + std::to_string(o.targetPoint);
            if (o.hasTargetPos) {
                char tb[96];
                std::snprintf(tb, sizeof(tb), " target_pos=(%.2f, %.2f, %.2f)", o.targetPos[0], o.targetPos[1], o.targetPos[2]);
                out += tb;
            }
            if (o.roomIdx != 0) out += " room=" + std::to_string(o.roomIdx);
            if (o.weatherKind != "rain" && !o.weatherKind.empty()) out += " weather_kind=" + o.weatherKind;
            if (o.slope[0] != 0.0f || o.slope[1] != 0.0f) {
                char sb[64];
                std::snprintf(sb, sizeof(sb), " slope=(%.3f, %.3f)", o.slope[0], o.slope[1]);
                out += sb;
            }
            if (!o.group.empty()) out += " group=" + o.group;
            out += "\n";
        }
    } else if (name == "place") {
        std::string kind = McpGetStr(args, "kind");
        if (kind.empty()) kind = "model";
        std::string id = McpGetStr(args, "id");
        double x = McpGetNum(args, "x", st.camPos[0]);
        double y = McpGetNum(args, "y", 0.0);
        double z = McpGetNum(args, "z", st.camPos[2]);
        /* Unique default id: kind_<n> skipping names already used. */
        if (id.empty()) {
            int n = (int)st.objects.size() + 1;
            for (;;) {
                id = kind + "_" + std::to_string(n);
                bool taken = false;
                for (const auto& e : st.objects) if (e.id == id) { taken = true; break; }
                if (!taken) break;
                n++;
            }
        } else {
            for (const auto& e : st.objects) {
                if (e.id == id) return "id already exists: " + id;
            }
        }
        PushUndo(st);
        EditorObject o;
        o.kind = kind;
        o.id = id;
        o.pos[0] = (float)x; o.pos[1] = (float)y; o.pos[2] = (float)z;
        /* Optional properties at place time (same names as set_object fields). */
        McpGetFloat3(args, "rot", "rot_x", "rot_y", "rot_z", o.rot);
        if (McpHasKey(args, "yaw")) o.rot[1] = (float)McpGetNum(args, "yaw", o.rot[1]);
        McpGetFloat3(args, "scale", "scale_x", "scale_y", "scale_z", o.scale);
        if (McpHasKey(args, "scale")) {
            std::string sv = McpGetStr(args, "scale");
            if (sv.find(',') == std::string::npos && !sv.empty() && sv[0] != '[') {
                float u = (float)std::atof(sv.c_str());
                o.scale[0] = o.scale[1] = o.scale[2] = u;
            }
        }
        if (McpHasKey(args, "chara")) o.chara = McpGetStr(args, "chara");
        if (McpHasKey(args, "item")) o.item = McpGetStr(args, "item");
        if (McpHasKey(args, "text")) o.text = McpGetStr(args, "text");
        if (McpHasKey(args, "flag")) o.flag = McpGetStr(args, "flag");
        if (McpHasKey(args, "activation")) o.activation = McpGetStr(args, "activation");
        if (McpHasKey(args, "once")) o.once = McpGetNum(args, "once", 0.0) != 0.0;
        if (McpHasKey(args, "state")) o.spawnState = (int)McpGetNum(args, "state", -1.0);
        if (McpHasKey(args, "room")) o.roomIdx = (int)McpGetNum(args, "room", 0.0);
        if (McpHasKey(args, "weather_kind")) o.weatherKind = McpGetStr(args, "weather_kind");
        if (McpHasKey(args, "group")) o.group = McpGetStr(args, "group");
        if (McpHasKey(args, "target_map")) o.targetMap = McpGetStr(args, "target_map");
        if (McpHasKey(args, "target_point")) o.targetPoint = (int)McpGetNum(args, "target_point", 0.0);
        {
            float tp[3] = {o.targetPos[0], o.targetPos[1], o.targetPos[2]};
            if (McpGetFloat3(args, "target_pos", "target_x", "target_y", "target_z", tp)) {
                o.targetPos[0] = tp[0]; o.targetPos[1] = tp[1]; o.targetPos[2] = tp[2];
                o.hasTargetPos = true;
            }
        }
        if (McpHasKey(args, "has_target_pos")) o.hasTargetPos = McpGetNum(args, "has_target_pos", 0.0) != 0.0;
        {
            float sl[2] = {0.0f, 0.0f};
            if (McpHasKey(args, "slope_x")) sl[0] = (float)McpGetNum(args, "slope_x", 0.0);
            if (McpHasKey(args, "slope_z")) sl[1] = (float)McpGetNum(args, "slope_z", 0.0);
            o.slope[0] = sl[0]; o.slope[1] = sl[1];
        }
        if (McpHasKey(args, "visible")) o.visible = McpGetNum(args, "visible", 1.0) != 0.0;
        if (McpHasKey(args, "locked")) o.locked = McpGetNum(args, "locked", 0.0) != 0.0;
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        out = "placed " + o.id + " [" + o.kind + "] at (" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ")";
    } else if (name == "move") {
        double dx = McpGetNum(args, "dx", 0.0), dy = McpGetNum(args, "dy", 0.0), dz = McpGetNum(args, "dz", 0.0);
        std::string id = McpGetStr(args, "id");
        std::vector<int> idx;
        if (!id.empty()) {
            int fi = McpFindObject(st, id);
            if (fi < 0) return "not found: " + id;
            idx.push_back(fi);
        } else {
            idx = SelectedObjectIndices(st);
        }
        if (idx.empty()) return "nothing selected";
        PushUndo(st);
        for (int i : idx) { st.objects[i].pos[0] += (float)dx; st.objects[i].pos[1] += (float)dy; st.objects[i].pos[2] += (float)dz; }
        st.unsaved = true;
        out = "moved " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "select") {
        if (McpGetFlag(args, "all", false)) {
            st.multiSelected.clear();
            for (int i = 0; i < (int)st.objects.size(); ++i) st.multiSelected.push_back(i);
            st.selectedIdx = -1;
            out = "selected all " + std::to_string(st.objects.size());
        } else if (McpGetFlag(args, "none", false)) {
            st.selectedIdx = -1;
            st.multiSelected.clear();
            out = "selection cleared";
        } else if (McpHasKey(args, "pattern")) {
            std::string pat = McpGetStr(args, "pattern");
            std::string lp = McpLowerAlnum(pat);
            st.multiSelected.clear();
            st.selectedIdx = -1;
            for (int i = 0; i < (int)st.objects.size(); ++i) {
                if (McpLowerAlnum(st.objects[i].id).find(lp) != std::string::npos) st.multiSelected.push_back(i);
            }
            if (!st.multiSelected.empty()) st.selectedIdx = st.multiSelected[0];
            out = "selected " + std::to_string(st.multiSelected.size()) + " matching '" + pat + "'";
        } else if (McpHasKey(args, "ids") || McpGetStr(args, "id").find(',') != std::string::npos) {
            std::vector<int> idx = McpResolveIds(st, args);
            if (idx.empty()) return "not found";
            st.multiSelected = idx;
            st.selectedIdx = idx[0];
            out = "selected " + std::to_string(idx.size()) + " object(s)";
        } else {
            std::string id = McpGetStr(args, "id");
            int fi = McpFindObject(st, id);
            if (fi < 0) return "not found: " + id;
            st.selectedIdx = fi;
            st.multiSelected.clear();
            out = "selected " + st.objects[fi].id;
        }
    } else if (name == "delete") {
        std::string id = McpGetStr(args, "id");
        std::vector<int> idx;
        if (!id.empty()) {
            int fi = McpFindObject(st, id);
            if (fi < 0) return "not found: " + id;
            idx.push_back(fi);
        } else {
            idx = SelectedObjectIndices(st);
        }
        if (idx.empty()) return "nothing selected";
        PushUndo(st);
        std::sort(idx.begin(), idx.end(), std::greater<int>());
        for (int i : idx) if (i >= 0 && i < (int)st.objects.size()) st.objects.erase(st.objects.begin() + i);
        st.selectedIdx = -1;
        st.multiSelected.clear();
        st.unsaved = true;
        out = "deleted " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "save") {
        if (st.openModMesh >= 0) SaveOpenModMesh(st);
        SaveModObjects(st);
        out = "saved";
    } else if (name == "undo") {
        DoUndo(st);
        out = "undo";
    } else if (name == "redo") {
        DoRedo(st);
        out = "redo";
    } else if (name == "open_map") {
        std::string m = McpGetStr(args, "map");
        if (m.empty()) return "missing map";
        st.currentMap = m;
        st.pendingLoadMap = m;
        st.pendingLoadFrames = 2;
        out = "opening " + m;
    } else if (name == "set_camera") {
        st.camPos[0] = (float)McpGetNum(args, "x", st.camPos[0]);
        st.camPos[1] = (float)McpGetNum(args, "y", st.camPos[1]);
        st.camPos[2] = (float)McpGetNum(args, "z", st.camPos[2]);
        if (McpHasKey(args, "yaw")) st.camYaw = (float)McpGetNum(args, "yaw", st.camYaw * 180.0f / 3.14159265f) * 3.14159265f / 180.0f;
        if (McpHasKey(args, "pitch")) st.camPitch = (float)McpGetNum(args, "pitch", st.camPitch * 180.0f / 3.14159265f) * 3.14159265f / 180.0f;
        if (McpHasKey(args, "fov")) st.camFov = (float)McpGetNum(args, "fov", st.camFov);
        if (McpHasKey(args, "speed")) st.camSpeed = (float)McpGetNum(args, "speed", st.camSpeed);
        out = "camera set";
    } else if (name == "command") {
        std::string line = McpGetStr(args, "line");
        ExecuteEditorCommand(st, line);
        out = "executed: " + line;
    } else if (name == "list_maps") {
        for (int i = 0; i < (int)(sizeof(kMapEntries) / sizeof(kMapEntries[0])); ++i) {
            out += kMapEntries[i].id;
            out += "  ";
            out += kMapEntries[i].title;
            out += "\n";
        }
    } else if (name == "list_meshes") {
        ScanModMeshes(st);
        for (const auto& mm : st.modMeshes) {
            out += mm.name;
            out += (st.openModMesh >= 0 && st.openModMesh < (int)st.modMeshes.size() && st.modMeshes[st.openModMesh].name == mm.name) ? "  (open)\n" : "\n";
        }
        if (out.empty()) out = "(no mod meshes)";
    } else if (name == "mesh_new") {
        std::string nm = McpGetStr(args, "name");
        if (nm.empty()) return "missing name";
        EditorState::ModMesh m;
        m.name = nm;
        SaveModMesh(st, m);
        ScanModMeshes(st);
        for (int i = 0; i < (int)st.modMeshes.size(); ++i) {
            if (st.modMeshes[i].name == nm) {
                st.loadedMeshVerts.clear();
                st.loadedMeshTris.clear();
                st.loadedMeshName = nm;
                st.openModMesh = i;
                break;
            }
        }
        out = "new mesh " + nm;
    } else if (name == "mesh_open") {
        std::string nm = McpGetStr(args, "name");
        ScanModMeshes(st);
        bool ok = false;
        for (int i = 0; i < (int)st.modMeshes.size(); ++i) {
            if (st.modMeshes[i].name == nm) { ok = OpenModMesh(st, i); break; }
        }
        out = ok ? ("opened mesh " + nm) : ("mesh not found: " + nm);
    } else if (name == "mesh_save") {
        out = SaveOpenModMesh(st) ? "saved mesh" : "no mod mesh open";
    } else if (name == "mesh_add") {
        std::string shape = McpGetStr(args, "shape");
        if (shape.empty()) shape = "box";
        float x = (float)McpGetNum(args, "x", st.camPos[0]);
        float y = (float)McpGetNum(args, "y", 0.0);
        float z = (float)McpGetNum(args, "z", st.camPos[2]);
        PushUndo(st);
        auto addQuad = [&](float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2, float z2, float x3, float y3, float z3) {
            u32 b = (u32)st.loadedMeshVerts.size();
            st.loadedMeshVerts.push_back({x0, y0, z0});
            st.loadedMeshVerts.push_back({x1, y1, z1});
            st.loadedMeshVerts.push_back({x2, y2, z2});
            st.loadedMeshVerts.push_back({x3, y3, z3});
            st.loadedMeshTris.push_back({b, b + 1, b + 2, 0, 0, 1, 0, 1, 1, st.previewTex});
            st.loadedMeshTris.push_back({b, b + 2, b + 3, 0, 0, 1, 1, 0, 1, st.previewTex});
        };
        if (shape == "quad") {
            addQuad(x - 2, y, z - 2, x + 2, y, z - 2, x + 2, y, z + 2, x - 2, y, z + 2);
        } else if (shape == "wall") {
            addQuad(x - 3, y, z, x + 3, y, z, x + 3, y + 3, z, x - 3, y + 3, z);
        } else if (shape == "stairs") {
            for (int i = 0; i < 6; ++i) {
                float y0 = y + i * 0.25f, y1 = y0 + 0.25f;
                float z0 = z + i * 0.4f, z1 = z0 + 0.4f;
                addQuad(x - 1.5f, y1, z0, x + 1.5f, y1, z0, x + 1.5f, y1, z1, x - 1.5f, y1, z1);
                addQuad(x - 1.5f, y0, z0, x + 1.5f, y0, z0, x + 1.5f, y1, z0, x - 1.5f, y1, z0);
            }
        } else {
            float s = 1.0f;
            addQuad(x - s, y, z + s, x + s, y, z + s, x + s, y + 2 * s, z + s, x - s, y + 2 * s, z + s);
            addQuad(x + s, y, z - s, x - s, y, z - s, x - s, y + 2 * s, z - s, x + s, y + 2 * s, z - s);
            addQuad(x - s, y, z - s, x - s, y, z + s, x - s, y + 2 * s, z + s, x - s, y + 2 * s, z - s);
            addQuad(x + s, y, z + s, x + s, y, z - s, x + s, y + 2 * s, z - s, x + s, y + 2 * s, z + s);
            addQuad(x - s, y + 2 * s, z + s, x + s, y + 2 * s, z + s, x + s, y + 2 * s, z - s, x - s, y + 2 * s, z - s);
        }
        st.unsaved = true;
        out = "added " + shape + " at (" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ")";
    } else if (name == "mesh_op") {
        std::string op = McpGetStr(args, "op");
        int face = (int)McpGetNum(args, "face", -1);
        if (face < 0) face = st.selectedTriIdx;
        if (face >= 0 && face < (int)st.loadedMeshTris.size()) {
            st.selectedTriIdx = face;
            st.selectedFaces.clear();
            st.selectedFaces.push_back(face);
        }
        out = DoMeshOp(st, op);
    } else if (name == "set_object") {
        std::string id = McpGetStr(args, "id");
        std::string field = McpGetStr(args, "field");
        int fi = McpFindObject(st, id);
        if (fi < 0) return "not found: " + id;
        EditorObject& o = st.objects[fi];
        double v = McpGetNum(args, "value", 0.0);
        std::string sv = McpGetStr(args, "value");
        PushUndo(st);
        if (field == "x") o.pos[0] = (float)v;
        else if (field == "y") o.pos[1] = (float)v;
        else if (field == "z") o.pos[2] = (float)v;
        else if (field == "yaw" || field == "rot_y") o.rot[1] = (float)v;
        else if (field == "scale") { o.scale[0] = o.scale[1] = o.scale[2] = (float)v; }
        else if (field == "room") o.roomIdx = (int)v;
        else if (field == "weather_kind") o.weatherKind = sv;
        else if (field == "group") o.group = sv;
        else if (field == "chara") o.chara = sv;
        else if (field == "flag") o.flag = sv;
        else if (field == "text") o.text = sv;
        else if (field == "item") o.item = sv;
        else if (field == "activation") o.activation = sv;
        else if (field == "target_map") o.targetMap = sv;
        else if (field == "target_point") o.targetPoint = (int)v;
        else if (field == "slope_x") o.slope[0] = (float)v;
        else if (field == "slope_z") o.slope[1] = (float)v;
        else if (field == "state") o.spawnState = (int)v;
        else if (field == "once") o.once = (v != 0.0);
        else if (field == "visible") o.visible = (v != 0.0);
        else if (field == "locked") o.locked = (v != 0.0);
        else if (field == "rot_x") o.rot[0] = (float)v;
        else if (field == "rot_z") o.rot[2] = (float)v;
        else if (field == "scale_x") o.scale[0] = (float)v;
        else if (field == "scale_y") o.scale[1] = (float)v;
        else if (field == "scale_z") o.scale[2] = (float)v;
        else if (field == "target_x") { o.targetPos[0] = (float)v; o.hasTargetPos = true; }
        else if (field == "target_y") { o.targetPos[1] = (float)v; o.hasTargetPos = true; }
        else if (field == "target_z") { o.targetPos[2] = (float)v; o.hasTargetPos = true; }
        else if (field == "has_target_pos") o.hasTargetPos = (v != 0.0);
        else {
            st.undoStack.pop_back();
            return "unknown field: " + field;
        }
        st.unsaved = true;
        out = "set " + field + " on " + o.id;
    } else if (name == "ground_at") {
        float gx = (float)McpGetNum(args, "x", st.camPos[0]);
        float gz = (float)McpGetNum(args, "z", st.camPos[2]);
        float gy;
        if (RaycastDownToMesh(st, gx, gz, st.camPos[1], gy))
            out = "ground y=" + std::to_string(gy);
        else
            out = "no ground at (" + std::to_string(gx) + ", " + std::to_string(gz) + ")";
    } else if (name == "list_cameras") {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "map camera zones: %zu\n", st.camZones.size());
        out = buf;
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            const auto& o = st.objects[i];
            if (o.kind != "camera") continue;
            std::snprintf(buf, sizeof(buf), "mod camera: %s pos=(%.2f, %.2f, %.2f) half=(%.2f, %.2f)\n",
                          o.id.c_str(), o.pos[0], o.pos[1], o.pos[2], o.scale[0], o.scale[2]);
            out += buf;
        }
    } else if (name == "collision_from_faces") {
        bool all = McpGetNum(args, "all", 0.0) != 0.0;
        int created = CollisionFromFaces(st, all);
        out = "created " + std::to_string(created) + " collision object(s)";
    } else if (name == "set_brush") {
        std::string tim = McpGetStr(args, "tim");
        const EditorState::DiscAsset* ta = FindTimAsset(st, tim);
        if (ta) {
            LoadTIMTextureFromDisc(st, *ta);
            out = "brush: " + st.previewTexName;
        } else {
            out = "TIM not found: " + tim;
        }
    } else if (name == "list_tims") {
        std::string filter = McpGetStr(args, "filter");
        int count = 0;
        for (const auto& a : st.discAssets) {
            if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
            if (!filter.empty() && a.name.find(filter) == std::string::npos) continue;
            if (count++ >= 100) break;
            out += a.name;
            out += "\n";
        }
        if (out.empty()) out = "(no TIMs match)";
    } else if (name == "screenshot") {
        std::error_code ec;
        fs::path dir = fs::path("mods") / st.currentMod / ".editor_work";
        fs::create_directories(dir, ec);
        fs::path outPath = dir / "screenshot.tga";
        std::snprintf(st.screenshotPath, sizeof(st.screenshotPath), "%s", outPath.string().c_str());
        out = "screenshot queued: " + outPath.string();
    } else if (name == "list_charas") {
        int cn = Pc_StoryMod_CharaCount();
        for (int i = 0; i < cn; ++i) {
            char line[128];
            std::snprintf(line, sizeof(line), "%s  state=%d\n", Pc_StoryMod_CharaName(i), Pc_StoryMod_CharaDefaultState(i));
            out += line;
        }
    } else if (name == "list_models") {
        std::string map = McpGetStr(args, "map");
        std::string filter = McpGetStr(args, "filter");
        int limit = (int)McpGetNum(args, "limit", 200.0);
        out = McpListModels(st, map, filter, limit);
    } else if (name == "list_map_spawns") {
        LoadMapSpawnsAndPoints(st);
        char line[256];
        for (const auto& sp : st.mapSpawns) {
            std::snprintf(line, sizeof(line), "%d: chara=%s pos=(%.2f, %.2f) rot=%.1f group=%d slot=%d diff=%s\n",
                          sp.slot, sp.chara.c_str(), sp.x, sp.z, sp.rotDeg, sp.group, sp.slot, sp.difficulty.c_str());
            out += line;
        }
        if (out.empty()) out = "(no spawns)";
    } else if (name == "list_map_points") {
        LoadMapSpawnsAndPoints(st);
        char line[160];
        for (const auto& mp : st.mapPoints) {
            std::snprintf(line, sizeof(line), "%d: pos=(%.2f, %.2f) param0=%d param1=%d\n",
                          mp.idx, mp.x, mp.z, mp.param0, mp.param1);
            out += line;
        }
        if (out.empty()) out = "(no map points)";
    } else if (name == "list_map_events") {
        LoadMapSpawnsAndPoints(st);
        char line[320];
        for (const auto& ev : st.mapEvents) {
            std::snprintf(line, sizeof(line), "%d: [%s] %s pos=(%.2f, %.2f) target=%s flag=%s req=%s\n",
                          ev.idx, ev.kind.c_str(), ev.label.c_str(), ev.x, ev.z,
                          ev.targetMap.c_str(), ev.flag.c_str(), ev.reqFlag.c_str());
            out += line;
        }
        if (out.empty()) out = "(no map events)";
    } else if (name == "batch") {
        std::string ops = McpGetStr(args, "ops");
        std::string result;
        size_t start = 0;
        while (start <= ops.size()) {
            size_t end = ops.find(';', start);
            std::string line = (end == std::string::npos) ? ops.substr(start) : ops.substr(start, end - start);
            start = (end == std::string::npos) ? ops.size() + 1 : end + 1;
            size_t b = line.find_first_not_of(" \t\r\n");
            if (b == std::string::npos) continue;
            size_t e = line.find_last_not_of(" \t\r\n");
            line = line.substr(b, e - b + 1);
            size_t sp = line.find_first_of(" \t");
            std::string tool = (sp == std::string::npos) ? line : line.substr(0, sp);
            std::string rest = (sp == std::string::npos) ? "" : line.substr(sp + 1);
            if (tool == "batch") { result += "batch cannot nest\n"; continue; }
            std::string jargs = "{";
            bool first = true;
            size_t p = 0;
            while (p < rest.size()) {
                while (p < rest.size() && (rest[p] == ' ' || rest[p] == '\t')) p++;
                if (p >= rest.size()) break;
                size_t kstart = p;
                while (p < rest.size() && rest[p] != '=' && rest[p] != ' ' && rest[p] != '\t') p++;
                std::string key = rest.substr(kstart, p - kstart);
                std::string val;
                if (p < rest.size() && rest[p] == '=') {
                    p++;
                    if (p < rest.size() && (rest[p] == '"' || rest[p] == '\'')) {
                        char q = rest[p++];
                        while (p < rest.size() && rest[p] != q) {
                            if (rest[p] == '\\' && p + 1 < rest.size()) { p++; val += rest[p++]; }
                            else val += rest[p++];
                        }
                        if (p < rest.size()) p++;
                    } else {
                        size_t vstart = p;
                        while (p < rest.size() && rest[p] != ' ' && rest[p] != '\t') p++;
                        val = rest.substr(vstart, p - vstart);
                    }
                } else if (key.empty()) {
                    p++;
                    continue;
                }
                if (key.empty()) continue;
                if (!first) jargs += ", ";
                first = false;
                jargs += "\"" + key + "\": \"";
                for (char c : val) {
                    if (c == '"' || c == '\\') jargs += '\\';
                    jargs += c;
                }
                jargs += "\"";
            }
            jargs += "}";
            result += McpToolCall(st, tool, jargs);
            result += "\n";
        }
        out = result.empty() ? "(empty batch)" : result;
    } else if (name == "validate_map") {
        std::string issues;
        int nDoor = 0, nSpawn = 0, nEvent = 0, nPickup = 0, nModel = 0;
        std::set<std::string> ids;
        auto ieq = [](const std::string& a, const char* b) {
            size_t bn = std::strlen(b);
            if (a.size() != bn) return false;
            for (size_t i = 0; i < bn; ++i) {
                char ca = a[i];
                if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
                if (ca != b[i]) return false;
            }
            return true;
        };
        auto issue = [&](const std::string& s) { issues += "- " + s + "\n"; };
        for (const auto& o : st.objects) {
            if (!ids.insert(o.id).second) issue("duplicate id: " + o.id);
            if (o.kind == "door") {
                nDoor++;
                if (o.targetMap.empty()) issue(o.id + ": door has no target_map");
                else {
                    bool found = false;
                    for (const auto& me : kMapEntries) if (o.targetMap == me.id) { found = true; break; }
                    if (!found) issue(o.id + ": unknown target_map '" + o.targetMap + "'");
                }
                if (!o.hasTargetPos) issue(o.id + ": door has no target_pos (falls back to target map's arrival point)");
            } else if (o.kind == "spawn") {
                nSpawn++;
                bool found = false;
                int cn = Pc_StoryMod_CharaCount();
                for (int i = 0; i < cn; ++i) {
                    if (ieq(o.chara, Pc_StoryMod_CharaName(i))) { found = true; break; }
                }
                if (!found) issue(o.id + ": unknown spawn chara '" + o.chara + "' (see list_charas)");
            } else if (o.kind == "event") {
                nEvent++;
                if (o.text.empty() && o.flag.empty()) issue(o.id + ": event has no text and no flag");
            } else if (o.kind == "pickup") {
                nPickup++;
                if (o.text.empty() && o.item.empty() && o.flag.empty()) issue(o.id + ": pickup has no item, text or flag");
            } else if (o.kind == "model") {
                nModel++;
                if (o.id.size() > 8) issue(o.id + ": model id longer than 8 chars (runtime reads 8)");
            }
            if (o.text.size() > 200) issue(o.id + ": text longer than 200 chars may be truncated");
        }
        char sum[256];
        std::snprintf(sum, sizeof(sum), "objects: %zu (door=%d spawn=%d event=%d pickup=%d model=%d)\n",
                      st.objects.size(), nDoor, nSpawn, nEvent, nPickup, nModel);
        out = std::string(sum) + (issues.empty() ? "no issues\n" : issues);
    } else if (name == "duplicate") {
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        float off[3] = {(float)McpGetNum(args, "dx", 1.0), (float)McpGetNum(args, "dy", 0.0), (float)McpGetNum(args, "dz", 0.0)};
        PushUndo(st);
        st.multiSelected.clear();
        std::string ids;
        for (int i : idx) {
            EditorObject o = st.objects[i];
            o.id = McpUniqueId(st, o.id + "_copy");
            o.pos[0] += off[0]; o.pos[1] += off[1]; o.pos[2] += off[2];
            st.objects.push_back(o);
            st.multiSelected.push_back((int)st.objects.size() - 1);
            if (!ids.empty()) ids += ", ";
            ids += o.id;
        }
        st.selectedIdx = st.multiSelected.back();
        st.unsaved = true;
        out = "duplicated " + std::to_string(idx.size()) + " -> " + ids;
    } else if (name == "copy") {
        bool cut = McpGetFlag(args, "cut", false);
        if (McpHasKey(args, "id") || McpHasKey(args, "ids")) {
            std::vector<int> idx = McpResolveIds(st, args);
            if (idx.empty()) return "not found";
            st.clipboard.clear();
            for (int i : idx) st.clipboard.push_back(st.objects[i]);
            if (cut) {
                PushUndo(st);
                std::sort(idx.begin(), idx.end(), std::greater<int>());
                for (int i : idx) if (i >= 0 && i < (int)st.objects.size()) st.objects.erase(st.objects.begin() + i);
                st.selectedIdx = -1;
                st.multiSelected.clear();
                st.unsaved = true;
            }
        } else {
            CopySelected(st, cut);
        }
        out = std::string(cut ? "cut " : "copied ") + std::to_string(st.clipboard.size()) + " object(s)";
    } else if (name == "paste") {
        if (st.clipboard.empty()) return "clipboard is empty";
        if (McpHasKey(args, "x") || McpHasKey(args, "y") || McpHasKey(args, "z")) {
            st.cursorPos[0] = (float)McpGetNum(args, "x", st.cursorPos[0]);
            st.cursorPos[1] = (float)McpGetNum(args, "y", st.cursorPos[1]);
            st.cursorPos[2] = (float)McpGetNum(args, "z", st.cursorPos[2]);
            st.hasCursor = true;
        }
        PasteClipboard(st);
        float dx = (float)McpGetNum(args, "dx", 0.0), dy = (float)McpGetNum(args, "dy", 0.0), dz = (float)McpGetNum(args, "dz", 0.0);
        if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
            for (int i : st.multiSelected) {
                if (i >= 0 && i < (int)st.objects.size()) {
                    st.objects[i].pos[0] += dx; st.objects[i].pos[1] += dy; st.objects[i].pos[2] += dz;
                }
            }
        }
        out = "pasted " + std::to_string(st.multiSelected.size()) + " object(s)";
    } else if (name == "translate") {
        float dx = (float)McpGetNum(args, "dx", McpGetNum(args, "x", 0.0));
        float dy = (float)McpGetNum(args, "dy", McpGetNum(args, "y", 0.0));
        float dz = (float)McpGetNum(args, "dz", McpGetNum(args, "z", 0.0));
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        PushUndo(st);
        for (int i : idx) { st.objects[i].pos[0] += dx; st.objects[i].pos[1] += dy; st.objects[i].pos[2] += dz; }
        st.unsaved = true;
        out = "translated " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "rotate") {
        std::string axis = McpGetStr(args, "axis");
        int ax = (axis == "x" || axis == "pitch") ? 0 : ((axis == "z" || axis == "roll") ? 2 : 1);
        float deg = (float)McpGetNum(args, "deg", McpGetNum(args, "angle", 0.0));
        if (ax == 0 && McpHasKey(args, "rot_x")) deg = (float)McpGetNum(args, "rot_x", deg);
        if (ax == 1 && McpHasKey(args, "rot_y")) deg = (float)McpGetNum(args, "rot_y", deg);
        if (ax == 2 && McpHasKey(args, "rot_z")) deg = (float)McpGetNum(args, "rot_z", deg);
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        PushUndo(st);
        for (int i : idx) st.objects[i].rot[ax] += deg;
        st.unsaved = true;
        out = "rotated " + std::to_string(idx.size()) + " object(s) by " + std::to_string(deg) + " deg on " + std::string(ax == 0 ? "x" : (ax == 1 ? "y" : "z"));
    } else if (name == "scale") {
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        float fx = 1.0f, fy = 1.0f, fz = 1.0f;
        float tri[3] = {1.0f, 1.0f, 1.0f};
        if (McpParseTriple(args, "scale", tri)) {
            fx = tri[0]; fy = tri[1]; fz = tri[2];
        } else {
            float f = (float)McpGetNum(args, "factor", McpGetNum(args, "f", McpGetNum(args, "value", McpGetNum(args, "scale", 1.0))));
            fx = (float)McpGetNum(args, "sx", f);
            fy = (float)McpGetNum(args, "sy", f);
            fz = (float)McpGetNum(args, "sz", f);
        }
        bool absolute = McpGetFlag(args, "set", false);
        PushUndo(st);
        for (int i : idx) {
            auto& o = st.objects[i];
            if (absolute) { o.scale[0] = fx; o.scale[1] = fy; o.scale[2] = fz; }
            else { o.scale[0] *= fx; o.scale[1] *= fy; o.scale[2] *= fz; }
        }
        st.unsaved = true;
        out = "scaled " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "mirror") {
        std::string axis = McpGetStr(args, "axis");
        int ax = (axis == "z") ? 2 : ((axis == "y") ? 1 : 0);
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        float pivot = (float)McpGetNum(args, "pivot", 0.0);
        PushUndo(st);
        for (int i : idx) {
            auto& o = st.objects[i];
            o.pos[ax] = 2.0f * pivot - o.pos[ax];
            if (ax == 0 || ax == 2) o.rot[1] = -o.rot[1];
        }
        st.unsaved = true;
        out = "mirrored " + std::to_string(idx.size()) + " object(s) on " + std::string(ax == 0 ? "x" : (ax == 1 ? "y" : "z"));
    } else if (name == "set_transform") {
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return (McpHasKey(args, "id") || McpHasKey(args, "ids")) ? "not found" : "nothing selected";
        PushUndo(st);
        bool any = false;
        for (int i : idx) {
            auto& o = st.objects[i];
            float pos[3] = {o.pos[0], o.pos[1], o.pos[2]};
            if (McpGetFloat3(args, "pos", "x", "y", "z", pos)) { o.pos[0] = pos[0]; o.pos[1] = pos[1]; o.pos[2] = pos[2]; any = true; }
            float rot[3] = {o.rot[0], o.rot[1], o.rot[2]};
            if (McpGetFloat3(args, "rot", "rot_x", "rot_y", "rot_z", rot)) { o.rot[0] = rot[0]; o.rot[1] = rot[1]; o.rot[2] = rot[2]; any = true; }
            if (McpHasKey(args, "yaw")) { o.rot[1] = (float)McpGetNum(args, "yaw", o.rot[1]); any = true; }
            float sc[3] = {o.scale[0], o.scale[1], o.scale[2]};
            if (McpGetFloat3(args, "scale", "scale_x", "scale_y", "scale_z", sc)) { o.scale[0] = sc[0]; o.scale[1] = sc[1]; o.scale[2] = sc[2]; any = true; }
            std::string sv = McpGetStr(args, "scale");
            if (!sv.empty() && (sv[0] == '-' || sv[0] == '+' || sv[0] == '.' || (sv[0] >= '0' && sv[0] <= '9'))) {
                float u = (float)std::atof(sv.c_str());
                o.scale[0] = o.scale[1] = o.scale[2] = u;
                any = true;
            }
            float tp[3] = {o.targetPos[0], o.targetPos[1], o.targetPos[2]};
            if (McpGetFloat3(args, "target_pos", "target_x", "target_y", "target_z", tp)) {
                o.targetPos[0] = tp[0]; o.targetPos[1] = tp[1]; o.targetPos[2] = tp[2]; o.hasTargetPos = true; any = true;
            }
        }
        if (!any) { st.undoStack.pop_back(); return "no transform fields given (x,y,z,rot,scale,target_pos)"; }
        st.unsaved = true;
        out = "set transform on " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "get_bounds") {
        std::vector<int> idx;
        if (McpGetFlag(args, "all", false)) {
            for (int i = 0; i < (int)st.objects.size(); ++i) idx.push_back(i);
        } else {
            idx = McpResolveIds(st, args);
        }
        if (idx.empty()) return "nothing selected";
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (int i : idx) {
            float a[3], b[3];
            McpObjectBox(st.objects[i], a, b);
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], a[k]); hi[k] = std::max(hi[k], b[k]); }
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%zu object(s) min=(%.2f, %.2f, %.2f) max=(%.2f, %.2f, %.2f) size=(%.2f, %.2f, %.2f)\n",
                      idx.size(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]);
        out = buf;
    } else if (name == "outliner") {
        std::string kind = McpGetStr(args, "kind");
        std::string group = McpGetStr(args, "group");
        std::map<std::string, int> counts;
        int shown = 0;
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            const auto& o = st.objects[i];
            counts[o.kind]++;
            if (!kind.empty() && o.kind != kind) continue;
            if (!group.empty() && o.group != group) continue;
            char line[256];
            std::snprintf(line, sizeof(line), "%d: %s [%s] pos=(%.2f, %.2f, %.2f)", i, o.id.c_str(), o.kind.c_str(), o.pos[0], o.pos[1], o.pos[2]);
            out += line;
            if (!o.visible) out += " !visible";
            if (o.locked) out += " locked";
            if (!o.group.empty()) out += " group=" + o.group;
            if (o.roomIdx != 0) out += " room=" + std::to_string(o.roomIdx);
            out += "\n";
            shown++;
        }
        std::string summary = "total=" + std::to_string(st.objects.size()) + " shown=" + std::to_string(shown);
        for (const auto& kv : counts) summary += " " + kv.first + "=" + std::to_string(kv.second);
        out = summary + "\n" + out;
    } else if (name == "place_model") {
        std::string m = McpGetStr(args, "model");
        std::string id = McpGetStr(args, "id");
        if (m.empty()) m = id;
        if (m.empty()) m = McpGetStr(args, "name");
        if (m.empty()) return "missing model";
        std::string a = McpInjectKind(args, "model");
        if (!McpHasKey(args, "id")) {
            a = McpInjectField(a, "\"id\":\"" + m + "\",");
        }
        out = McpToolCall(st, "place", a);
    } else if (name == "create") {
        std::string kind = McpGetStr(args, "kind");
        if (kind.empty()) kind = McpGetStr(args, "type");
        if (kind.empty()) return "missing kind";
        if (kind == "floor") out = McpToolCall(st, "add_floor", args);
        else if (kind == "wall") out = McpToolCall(st, "add_wall", args);
        else if (kind == "camera" || kind == "camera_zone") out = McpPlaceWithDefaults(st, args, "camera", 6.0f, 2.0f, 6.0f, true, 0.0f);
        else if (kind == "event") out = McpPlaceWithDefaults(st, args, "event", 1.0f, 1.0f, 1.0f, true, 0.0f);
        else if (kind == "spawn") out = McpPlaceWithDefaults(st, args, "spawn", 0.8f, 1.8f, 0.8f, true, 0.0f);
        else if (kind == "pickup") out = McpPlaceWithDefaults(st, args, "pickup", 1.0f, 1.0f, 1.0f, true, 0.0f);
        else if (kind == "door") out = McpPlaceWithDefaults(st, args, "door", 1.0f, 2.2f, 0.2f, true, 0.0f);
        else if (kind == "room") out = McpPlaceWithDefaults(st, args, "room", 10.0f, 4.0f, 10.0f, true, 0.0f);
        else if (kind == "weather" || kind == "weather_zone") out = McpPlaceWithDefaults(st, args, "weather", 8.0f, 4.0f, 8.0f, true, 0.0f);
        else out = McpPlaceWithDefaults(st, args, kind.c_str(), 1.0f, 1.0f, 1.0f, false, 0.0f);
    } else if (name == "add_floor") {
        EditorObject o;
        o.kind = "floor";
        o.id = McpGetStr(args, "id");
        if (o.id.empty()) o.id = McpUniqueId(st, "floor");
        else if (McpFindObject(st, o.id) >= 0) return "id already exists: " + o.id;
        bool corners = McpHasKey(args, "x0") && McpHasKey(args, "z0") && McpHasKey(args, "x1") && McpHasKey(args, "z1");
        if (corners) {
            float x0 = (float)McpGetNum(args, "x0", 0.0), z0 = (float)McpGetNum(args, "z0", 0.0);
            float x1 = (float)McpGetNum(args, "x1", 0.0), z1 = (float)McpGetNum(args, "z1", 0.0);
            o.pos[0] = (x0 + x1) * 0.5f;
            o.pos[2] = (z0 + z1) * 0.5f;
            o.scale[0] = std::max(0.2f, std::fabs(x1 - x0));
            o.scale[2] = std::max(0.2f, std::fabs(z1 - z0));
        } else {
            o.pos[0] = (float)McpGetNum(args, "x", st.camPos[0]);
            o.pos[2] = (float)McpGetNum(args, "z", st.camPos[2]);
            o.scale[0] = (float)McpGetNum(args, "sx", McpGetNum(args, "w", 4.0));
            o.scale[2] = (float)McpGetNum(args, "sz", McpGetNum(args, "d", 4.0));
        }
        o.pos[1] = (float)McpGetNum(args, "y", -0.1f);
        o.scale[1] = (float)McpGetNum(args, "sy", 0.1f);
        if (McpHasKey(args, "slope_x")) o.slope[0] = (float)McpGetNum(args, "slope_x", 0.0);
        if (McpHasKey(args, "slope_z")) o.slope[1] = (float)McpGetNum(args, "slope_z", 0.0);
        o.roomIdx = (int)McpGetNum(args, "room", st.activeRoomFilter >= 0 ? (double)st.activeRoomFilter : 0.0);
        PushUndo(st);
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        out = "placed " + o.id + " [floor]";
    } else if (name == "add_wall") {
        EditorObject o;
        o.kind = "wall";
        o.id = McpGetStr(args, "id");
        if (o.id.empty()) o.id = McpUniqueId(st, "wall");
        else if (McpFindObject(st, o.id) >= 0) return "id already exists: " + o.id;
        bool line = McpHasKey(args, "x0") && McpHasKey(args, "z0") && McpHasKey(args, "x1") && McpHasKey(args, "z1");
        float height = (float)McpGetNum(args, "height", McpGetNum(args, "sy", 2.5));
        float thick = (float)McpGetNum(args, "thickness", 0.2f);
        if (line) {
            float x0 = (float)McpGetNum(args, "x0", 0.0), z0 = (float)McpGetNum(args, "z0", 0.0);
            float x1 = (float)McpGetNum(args, "x1", 0.0), z1 = (float)McpGetNum(args, "z1", 0.0);
            float dx = x1 - x0, dz = z1 - z0;
            float len = std::sqrt(dx * dx + dz * dz);
            if (len < 1e-4f) return "wall points are identical";
            o.pos[0] = (x0 + x1) * 0.5f;
            o.pos[2] = (z0 + z1) * 0.5f;
            o.scale[0] = std::max(0.2f, len);
            o.scale[2] = thick;
            o.rot[1] = (float)(-std::atan2(dz, dx) * 180.0 / 3.14159265358979);
        } else {
            o.pos[0] = (float)McpGetNum(args, "x", st.camPos[0]);
            o.pos[2] = (float)McpGetNum(args, "z", st.camPos[2]);
            o.scale[0] = (float)McpGetNum(args, "sx", McpGetNum(args, "w", 4.0));
            o.scale[2] = (float)McpGetNum(args, "sz", McpGetNum(args, "d", 0.2));
        }
        o.pos[1] = (float)McpGetNum(args, "y", 0.0f);
        o.scale[1] = height;
        o.roomIdx = (int)McpGetNum(args, "room", st.activeRoomFilter >= 0 ? (double)st.activeRoomFilter : 0.0);
        PushUndo(st);
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        out = "placed " + o.id + " [wall]";
    } else if (name == "add_event") {
        out = McpPlaceWithDefaults(st, args, "event", 1.0f, 1.0f, 1.0f, true, 0.0f);
    } else if (name == "add_room") {
        out = McpPlaceWithDefaults(st, args, "room", 10.0f, 4.0f, 10.0f, true, 0.0f);
    } else if (name == "add_weather") {
        out = McpPlaceWithDefaults(st, args, "weather", 8.0f, 4.0f, 8.0f, true, 0.0f);
    } else if (name == "add_camera" || name == "add_camera_zone") {
        out = McpPlaceWithDefaults(st, args, "camera", 6.0f, 2.0f, 6.0f, true, 0.0f);
    } else if (name == "set_number") {
        std::string f = McpGetStr(args, "field");
        if (f.empty()) f = McpGetStr(args, "key");
        if (f.empty()) f = McpGetStr(args, "name");
        if (f.empty()) return "missing field";
        std::string id = McpGetStr(args, "id");
        std::string a2 = "{\"field\":\"" + f + "\",\"value\":\"" + std::to_string(McpGetNum(args, "value", 0.0)) + "\"";
        if (!id.empty()) a2 += ",\"id\":\"" + id + "\"";
        a2 += "}";
        out = McpToolCall(st, "set_object", a2);
    } else if (name == "set_points") {
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return "nothing selected";
        if (!McpHasKey(args, "x0") && !McpHasKey(args, "z0") && !McpHasKey(args, "x1") && !McpHasKey(args, "z1"))
            return "need x0,z0,x1,z1";
        PushUndo(st);
        for (int i : idx) {
            auto& o = st.objects[i];
            float x0 = (float)McpGetNum(args, "x0", o.pos[0] - 0.5f * o.scale[0]);
            float z0 = (float)McpGetNum(args, "z0", o.pos[2] - 0.5f * o.scale[2]);
            float x1 = (float)McpGetNum(args, "x1", o.pos[0] + 0.5f * o.scale[0]);
            float z1 = (float)McpGetNum(args, "z1", o.pos[2] + 0.5f * o.scale[2]);
            o.pos[0] = (x0 + x1) * 0.5f;
            o.pos[2] = (z0 + z1) * 0.5f;
            o.scale[0] = std::max(0.05f, std::fabs(x1 - x0));
            o.scale[2] = std::max(0.05f, std::fabs(z1 - z0));
            if (McpHasKey(args, "y0") || McpHasKey(args, "y1")) {
                float y0 = (float)McpGetNum(args, "y0", o.pos[1]);
                float y1 = (float)McpGetNum(args, "y1", o.pos[1] + o.scale[1]);
                o.pos[1] = std::min(y0, y1);
                o.scale[1] = std::max(0.05f, std::fabs(y1 - y0));
            }
        }
        st.unsaved = true;
        out = "set points on " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "set_triple") {
        std::vector<int> idx = McpResolveIds(st, args);
        if (idx.empty()) return "nothing selected";
        std::string field = McpGetStr(args, "field");
        if (field.empty()) field = McpGetStr(args, "key");
        if (field.empty()) field = "pos";
        if (!(field == "pos" || field == "position" || field == "rot" || field == "rotation" || field == "scale" || field == "target_pos" || field == "target"))
            return "unknown field: " + field;
        float v[3] = {0.0f, 0.0f, 0.0f};
        bool got = McpParseTriple(args, "value", v);
        if (!got) got = McpParseTriple(args, "v", v);
        if (!got && (McpHasKey(args, "x") || McpHasKey(args, "y") || McpHasKey(args, "z"))) {
            v[0] = (float)McpGetNum(args, "x", 0.0);
            v[1] = (float)McpGetNum(args, "y", 0.0);
            v[2] = (float)McpGetNum(args, "z", 0.0);
            got = true;
        }
        if (!got) return "missing value (use value=\"x,y,z\" or [x,y,z])";
        PushUndo(st);
        for (int i : idx) {
            auto& o = st.objects[i];
            if (field == "pos" || field == "position") { o.pos[0] = v[0]; o.pos[1] = v[1]; o.pos[2] = v[2]; }
            else if (field == "rot" || field == "rotation") { o.rot[0] = v[0]; o.rot[1] = v[1]; o.rot[2] = v[2]; }
            else if (field == "scale") { o.scale[0] = v[0]; o.scale[1] = v[1]; o.scale[2] = v[2]; }
            else { o.targetPos[0] = v[0]; o.targetPos[1] = v[1]; o.targetPos[2] = v[2]; o.hasTargetPos = true; }
        }
        st.unsaved = true;
        out = "set " + field + " on " + std::to_string(idx.size()) + " object(s)";
    } else if (name == "finish_shape") {
        if (st.toolPoints.size() < 2) return "not enough points (click 2 ground points with colfloor/colwall tool, or use add_floor/add_wall)";
        const auto p0 = st.toolPoints[0];
        const auto p1 = st.toolPoints[1];
        bool isFloor = (st.tool != ToolKind::ColWall);
        PushUndo(st);
        EditorObject o;
        o.kind = isFloor ? "floor" : "wall";
        o.id = McpUniqueId(st, isFloor ? "floor" : "wall");
        o.pos[0] = (p0[0] + p1[0]) * 0.5f;
        o.pos[1] = isFloor ? -0.1f : 0.0f;
        o.pos[2] = (p0[2] + p1[2]) * 0.5f;
        o.scale[0] = std::max(0.2f, std::fabs(p1[0] - p0[0]));
        o.scale[1] = isFloor ? 0.1f : 2.5f;
        o.scale[2] = std::max(0.2f, std::fabs(p1[2] - p0[2]));
        o.roomIdx = st.activeRoomFilter >= 0 ? st.activeRoomFilter : 0;
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.toolPoints.clear();
        st.tool = ToolKind::None;
        st.unsaved = true;
        out = "created " + o.id + " [" + o.kind + "]";
    } else if (name == "list_pieces") {
        std::string filter = McpGetStr(args, "filter");
        char line[320];
        std::snprintf(line, sizeof(line), "world pieces: %zu\n", st.worldInstances.size());
        out = line;
        int count = 0;
        for (int i = 0; i < (int)st.worldInstances.size(); ++i) {
            const auto& wi = st.worldInstances[i];
            if (!filter.empty() && wi.name.find(filter) == std::string::npos) continue;
            std::snprintf(line, sizeof(line), "%d: %s pos=(%.2f, %.2f, %.2f) verts=%zu bounds=(%.1f,%.1f,%.1f)-(%.1f,%.1f,%.1f)%s\n",
                          i, wi.name.c_str(), wi.pos[0], wi.pos[1], wi.pos[2], wi.vEnd - wi.vStart,
                          wi.minB[0], wi.minB[1], wi.minB[2], wi.maxB[0], wi.maxB[1], wi.maxB[2], wi.isGlobal ? " global" : "");
            out += line;
            if (++count >= 400) { out += "...\n"; break; }
        }
        if (st.worldInstances.empty()) out += "(no world pieces loaded - open a map first)\n";
    } else if (name == "hide_piece" || name == "show_piece") {
        std::string pname = McpGetStr(args, "name");
        if (pname.empty()) pname = McpGetStr(args, "piece");
        if (pname.empty()) return "missing name";
        bool hide = (name == "hide_piece");
        if (name == "hide_piece" && McpHasKey(args, "hidden")) hide = McpGetFlag(args, "hidden", true);
        if (name == "show_piece") hide = false;
        int wi = -1;
        for (int i = 0; i < (int)st.worldInstances.size(); ++i) if (st.worldInstances[i].name == pname) { wi = i; break; }
        if (wi < 0) {
            for (int i = 0; i < (int)st.worldInstances.size(); ++i) if (st.worldInstances[i].name.find(pname) != std::string::npos) { wi = i; break; }
        }
        if (wi < 0) return "piece not found: " + pname + " (see list_pieces)";
        std::string full = st.worldInstances[wi].name;
        bool exists = false;
        for (const auto& o : st.objects) if (o.kind == "hidden" && o.id == full) { exists = true; break; }
        if (hide) {
            if (exists) return "already hidden: " + full;
            PushUndo(st);
            EditorObject ho;
            ho.id = full;
            ho.kind = "hidden";
            ho.pos[0] = st.worldInstances[wi].pos[0]; ho.pos[1] = st.worldInstances[wi].pos[1]; ho.pos[2] = st.worldInstances[wi].pos[2];
            st.objects.push_back(ho);
            st.unsaved = true;
            out = "hid " + full;
        } else {
            if (!exists) return "not hidden: " + full;
            PushUndo(st);
            for (int oi = (int)st.objects.size() - 1; oi >= 0; --oi) {
                if (st.objects[oi].kind == "hidden" && st.objects[oi].id == full) st.objects.erase(st.objects.begin() + oi);
            }
            st.unsaved = true;
            out = "showed " + full;
        }
    } else if (name == "copy_into_mod") {
        std::string pname = McpGetStr(args, "name");
        if (pname.empty()) pname = McpGetStr(args, "piece");
        int wi = -1;
        if (McpHasKey(args, "index")) {
            int k = (int)McpGetNum(args, "index", -1.0);
            if (k >= 0 && k < (int)st.worldInstances.size()) wi = k;
        } else if (!pname.empty()) {
            for (int i = 0; i < (int)st.worldInstances.size(); ++i) if (st.worldInstances[i].name == pname) { wi = i; break; }
            if (wi < 0) for (int i = 0; i < (int)st.worldInstances.size(); ++i) if (st.worldInstances[i].name.find(pname) != std::string::npos) { wi = i; break; }
        } else if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
            wi = st.selectedWorldIdx;
        }
        if (wi < 0) return "piece not found (see list_pieces)";
        const auto& w = st.worldInstances[wi];
        if (w.vEnd <= w.vStart || w.vEnd > st.loadedMeshVerts.size()) return "piece has no geometry";
        EditorState::ModMesh mm;
        mm.name = McpGetStr(args, "as");
        if (mm.name.empty()) mm.name = McpSanitizeName(w.name);
        for (size_t vi = w.vStart; vi < w.vEnd; ++vi) mm.verts.push_back(st.loadedMeshVerts[vi]);
        for (const auto& t : st.loadedMeshTris) {
            if (t.i0 < w.vStart || t.i0 >= w.vEnd || t.i1 < w.vStart || t.i1 >= w.vEnd || t.i2 < w.vStart || t.i2 >= w.vEnd) continue;
            EditorState::MeshTri nt = t;
            nt.i0 -= (u32)w.vStart; nt.i1 -= (u32)w.vStart; nt.i2 -= (u32)w.vStart;
            mm.tris.push_back(nt);
        }
        if (mm.tris.empty()) return "piece has no triangles";
        SaveModMesh(st, mm);
        ScanModMeshes(st);
        bool hideOrig = McpGetFlag(args, "hide_original", true);
        PushUndo(st);
        EditorObject mo;
        mo.kind = "mesh";
        mo.id = mm.name;
        st.objects.push_back(mo);
        if (hideOrig) {
            bool exists = false;
            for (const auto& o : st.objects) if (o.kind == "hidden" && o.id == w.name) { exists = true; break; }
            if (!exists) {
                EditorObject ho;
                ho.id = w.name;
                ho.kind = "hidden";
                ho.pos[0] = w.pos[0]; ho.pos[1] = w.pos[1]; ho.pos[2] = w.pos[2];
                st.objects.push_back(ho);
            }
        }
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        char buf[320];
        std::snprintf(buf, sizeof(buf), "copied piece %s into mod mesh %s (%zu verts, %zu tris)%s",
                      w.name.c_str(), mm.name.c_str(), mm.verts.size(), mm.tris.size(), hideOrig ? ", original hidden" : "");
        out = buf;
    } else if (name == "list_markers") {
        LoadMapSpawnsAndPoints(st);
        char line[320];
        out = "mod markers:\n";
        for (const auto& o : st.objects) {
            if (o.kind != "event" && o.kind != "spawn" && o.kind != "pickup" && o.kind != "door" && o.kind != "camera" && o.kind != "room" && o.kind != "weather") continue;
            std::snprintf(line, sizeof(line), "  %s [%s] pos=(%.2f, %.2f, %.2f)\n", o.id.c_str(), o.kind.c_str(), o.pos[0], o.pos[1], o.pos[2]);
            out += line;
        }
        std::snprintf(line, sizeof(line), "map spawns: %zu\n", st.mapSpawns.size());
        out += line;
        for (const auto& sp : st.mapSpawns) {
            std::snprintf(line, sizeof(line), "  %d: %s pos=(%.2f, %.2f) rot=%.1f group=%d\n", sp.slot, sp.chara.c_str(), sp.x, sp.z, sp.rotDeg, sp.group);
            out += line;
        }
        std::snprintf(line, sizeof(line), "map events: %zu\n", st.mapEvents.size());
        out += line;
        for (const auto& ev : st.mapEvents) {
            std::snprintf(line, sizeof(line), "  %d: [%s] %s pos=(%.2f, %.2f)\n", ev.idx, ev.kind.c_str(), ev.label.c_str(), ev.x, ev.z);
            out += line;
        }
        std::snprintf(line, sizeof(line), "map points: %zu\n", st.mapPoints.size());
        out += line;
        for (const auto& mp : st.mapPoints) {
            std::snprintf(line, sizeof(line), "  %d: pos=(%.2f, %.2f) param0=%d param1=%d\n", mp.idx, mp.x, mp.z, mp.param0, mp.param1);
            out += line;
        }
        std::snprintf(line, sizeof(line), "game camera zones: %zu\n", st.camZones.size());
        out += line;
    } else if (name == "list_rooms") {
        char line[256];
        std::snprintf(line, sizeof(line), "detected rooms: %zu (active filter: %d)\n", st.detectedRooms.size(), st.activeRoomFilter);
        out = line;
        for (int i = 0; i < (int)st.detectedRooms.size(); ++i) {
            const auto& r = st.detectedRooms[i];
            std::snprintf(line, sizeof(line), "%d: %s center=(%.2f, %.2f, %.2f) objs=%d cell=(%d, %d)%s\n",
                          i, r.name.c_str(), r.cx, r.cy, r.cz, r.objCount, r.cellX, r.cellZ, (i == st.activeRoomFilter) ? " [active]" : "");
            out += line;
        }
        for (const auto& o : st.objects) {
            if (o.kind != "room") continue;
            std::snprintf(line, sizeof(line), "mod room: %s pos=(%.2f, %.2f, %.2f) size=(%.1f, %.1f, %.1f) room=%d\n",
                          o.id.c_str(), o.pos[0], o.pos[1], o.pos[2], o.scale[0], o.scale[1], o.scale[2], o.roomIdx);
            out += line;
        }
    } else if (name == "room") {
        if (McpGetFlag(args, "list", false)) {
            out = McpToolCall(st, "list_rooms", "{}");
        } else {
            std::string rn = McpGetStr(args, "name");
            if (McpGetFlag(args, "none", false) || McpGetFlag(args, "clear", false) || rn == "none" || rn == "all") {
                st.activeRoomFilter = -1;
                out = "room filter cleared";
            } else {
                int ridx = -1;
                if (McpHasKey(args, "index")) {
                    ridx = (int)McpGetNum(args, "index", -1.0);
                } else if (!rn.empty()) {
                    for (int i = 0; i < (int)st.detectedRooms.size(); ++i) {
                        if (st.detectedRooms[i].name.find(rn) != std::string::npos) { ridx = i; break; }
                    }
                } else if (McpHasKey(args, "id")) {
                    int fi = McpFindObject(st, McpGetStr(args, "id"));
                    if (fi < 0) return "not found: " + McpGetStr(args, "id");
                    ridx = st.objects[fi].roomIdx;
                }
                if (ridx < 0) return "room not found (use list_rooms)";
                st.activeRoomFilter = ridx;
                if (McpGetFlag(args, "goto", false) || McpGetFlag(args, "fly", false)) {
                    if (ridx < (int)st.detectedRooms.size()) {
                        const auto& r = st.detectedRooms[ridx];
                        st.camPos[0] = r.cx; st.camPos[1] = r.cy + 6.0f; st.camPos[2] = r.cz + 10.0f;
                        st.camPitch = -0.5f; st.camYaw = 0.0f;
                    }
                }
                out = "room filter: " + std::to_string(ridx);
                if (ridx < (int)st.detectedRooms.size()) out += " (" + st.detectedRooms[ridx].name + ")";
            }
        }
    } else if (name == "raycast") {
        float gx = (float)McpGetNum(args, "x", st.camPos[0]);
        float gz = (float)McpGetNum(args, "z", st.camPos[2]);
        float fromY = (float)McpGetNum(args, "from_y", st.camPos[1]);
        float gy;
        if (RaycastDownToMesh(st, gx, gz, fromY, gy)) out = "ground y=" + std::to_string(gy);
        else out = "no ground at (" + std::to_string(gx) + ", " + std::to_string(gz) + ")";
    } else if (name == "eyedropper") {
        int face = (int)McpGetNum(args, "face", (double)st.selectedTriIdx);
        if (face < 0 || face >= (int)st.loadedMeshTris.size()) return "no face selected (pass face=N)";
        const auto& tr = st.loadedMeshTris[face];
        if (tr.texId == 0) return "face " + std::to_string(face) + " has no texture";
        st.previewTex = tr.texId;
        st.previewTexName = TexKeyForId(st, tr.texId);
        auto sz = st.texSizeCache.find(tr.texId);
        if (sz != st.texSizeCache.end()) { st.previewTexW = sz->second.first; st.previewTexH = sz->second.second; }
        out = "brush: " + st.previewTexName;
    } else if (name == "list_textures") {
        std::string filter = McpGetStr(args, "filter");
        int limit = (int)McpGetNum(args, "limit", 200.0);
        out = "brush: " + (st.previewTexName.empty() ? std::string("(none)") : st.previewTexName) + "\n";
        int count = 0;
        for (const auto& a : st.discAssets) {
            if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
            if (!filter.empty() && a.name.find(filter) == std::string::npos) continue;
            if (count >= limit) break;
            out += a.name;
            out += "\n";
            count++;
        }
        if (count == 0) out += "(no TIMs match)\n";
    } else if (name == "list_backups") {
        std::error_code ec;
        fs::path bRoot = fs::path("mods") / st.currentMod / ".editor_backups";
        std::vector<std::string> backups;
        if (fs::exists(bRoot, ec)) {
            for (const auto& e : fs::directory_iterator(bRoot, ec))
                if (e.is_directory(ec)) backups.push_back(e.path().filename().string());
        }
        std::sort(backups.begin(), backups.end(), std::greater<std::string>());
        char line[256];
        std::snprintf(line, sizeof(line), "backups for %s: %zu\n", st.currentMod.c_str(), backups.size());
        out = line;
        for (const auto& b : backups) {
            fs::path f = bRoot / b / "maps" / st.currentMap / "editor_objects.json";
            std::snprintf(line, sizeof(line), "%s%s\n", b.c_str(), fs::exists(f, ec) ? "  (has current map)" : "");
            out += line;
        }
        if (backups.empty()) out += "(none)\n";
    } else if (name == "restore_backup") {
        std::error_code ec;
        fs::path bRoot = fs::path("mods") / st.currentMod / ".editor_backups";
        std::string b = McpGetStr(args, "name");
        if (b.empty()) {
            std::vector<std::string> backups;
            if (fs::exists(bRoot, ec)) {
                for (const auto& e : fs::directory_iterator(bRoot, ec))
                    if (e.is_directory(ec)) backups.push_back(e.path().filename().string());
            }
            std::sort(backups.begin(), backups.end(), std::greater<std::string>());
            if (backups.empty()) return "no backups";
            b = backups.front();
        }
        fs::path src = bRoot / b / "maps" / st.currentMap / "editor_objects.json";
        fs::path dst = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "editor_objects.json";
        if (!fs::exists(src, ec)) return "backup " + b + " has no editor_objects.json for " + st.currentMap;
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) return "restore failed: " + ec.message();
        LoadModObjects(st);
        out = "restored backup " + b + " for " + st.currentMap + " (" + std::to_string(st.objects.size()) + " objects)";
    } else if (name == "unused_files") {
        std::error_code ec;
        fs::path modRoot = fs::path("mods") / st.currentMod;
        std::string corpus;
        auto slurp = [&](const fs::path& p) {
            FILE* f = std::fopen(p.string().c_str(), "rb");
            if (!f) return;
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) corpus.append(buf, n);
            std::fclose(f);
        };
        fs::path mapsDir = modRoot / "maps";
        if (fs::exists(mapsDir, ec)) {
            for (const auto& me : fs::directory_iterator(mapsDir, ec)) slurp(me.path() / "editor_objects.json");
        }
        fs::path scriptsDir = modRoot / "scripts";
        if (fs::exists(scriptsDir, ec)) {
            for (const auto& se : fs::directory_iterator(scriptsDir, ec))
                if (se.is_regular_file(ec)) slurp(se.path());
        }
        slurp(modRoot / "items.json");
        slurp(modRoot / "weapons.json");
        slurp(modRoot / "mod.json");
        std::string report;
        auto scanDir = [&](const char* sub, bool meshStyle) {
            fs::path d = modRoot / sub;
            if (!fs::exists(d, ec)) return;
            for (const auto& e : fs::directory_iterator(d, ec)) {
                if (!e.is_regular_file(ec)) continue;
                std::string fn = e.path().filename().string();
                std::string base = fn;
                if (meshStyle) {
                    if (fn.size() <= 11 || fn.substr(fn.size() - 11) != ".mesh.json") continue;
                    base = fn.substr(0, fn.size() - 11);
                } else {
                    size_t dot = fn.find_last_of('.');
                    if (dot != std::string::npos) base = fn.substr(0, dot);
                }
                if (corpus.find(base) == std::string::npos) report += std::string(sub) + "/" + fn + "\n";
            }
        };
        scanDir("meshes", true);
        scanDir("models", false);
        scanDir("sfx", false);
        scanDir("portraits", false);
        scanDir("textures", false);
        out = report.empty() ? "no unused files\n" : ("unused files:\n" + report);
    } else if (name == "mods") {
        std::error_code ec;
        fs::path root = "mods";
        out = "current: " + st.currentMod + "\n";
        if (fs::exists(root, ec)) {
            std::vector<std::string> names;
            for (const auto& e : fs::directory_iterator(root, ec))
                if (e.is_directory(ec)) names.push_back(e.path().filename().string());
            std::sort(names.begin(), names.end());
            for (const auto& nm : names) {
                std::string title;
                fs::path mj = root / nm / "mod.json";
                FILE* f = std::fopen(mj.string().c_str(), "rb");
                if (f) {
                    char buf[2048];
                    size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
                    std::fclose(f);
                    buf[n] = '\0';
                    std::string t(buf, n);
                    size_t p = t.find("\"title\"");
                    if (p != std::string::npos) {
                        size_t c = t.find(':', p);
                        size_t q1 = (c != std::string::npos) ? t.find('"', c + 1) : std::string::npos;
                        size_t q2 = (q1 != std::string::npos) ? t.find('"', q1 + 1) : std::string::npos;
                        if (q2 != std::string::npos) title = t.substr(q1 + 1, q2 - q1 - 1);
                    }
                }
                out += nm + (nm == st.currentMod ? " *" : "") + (title.empty() ? "" : " - " + title) + "\n";
            }
        }
    } else if (name == "choose_mod") {
        std::string mid = McpGetStr(args, "id");
        if (mid.empty()) mid = McpGetStr(args, "mod");
        if (mid.empty()) return "missing id";
        std::error_code ec;
        if (!fs::exists(fs::path("mods") / mid, ec)) return "mod not found: " + mid;
        st.currentMod = mid;
        LoadModObjects(st);
        LoadLuaScript(st);
        ScanModMeshes(st);
        st.openModMesh = -1;
        out = "mod " + mid + " (" + std::to_string(st.objects.size()) + " objects on " + st.currentMap + ")";
    } else if (name == "choose_model") {
        std::string m = McpGetStr(args, "model");
        if (m.empty()) m = McpGetStr(args, "name");
        if (m.empty()) return "missing model";
        int cn = Pc_StoryMod_CharaCount();
        for (int i = 0; i < cn; ++i) {
            if (m == Pc_StoryMod_CharaName(i)) {
                for (int ci = 0; ci < (int)(sizeof(kCharaList) / sizeof(kCharaList[0])); ++ci) {
                    if (kCharaList[ci].name == m) { LoadPreviewChara(st, kCharaList[ci]); return "loaded chara " + m; }
                }
            }
        }
        for (const auto& a : st.discAssets) {
            if (a.name == m) { LoadPreviewPlm(st, a); return "loaded model " + m; }
        }
        for (const auto& a : st.discAssets) {
            if (a.name.find(m) == std::string::npos || a.name.size() < 4) continue;
            std::string ext = a.name.substr(a.name.size() - 4);
            if (ext == ".PLM" || ext == ".IPD") { LoadPreviewPlm(st, a); return "loaded model " + a.name; }
        }
        return "model not found: " + m + " (see list_models)";
    } else if (name == "story") {
        std::error_code ec;
        fs::path mj = fs::path("mods") / st.currentMod / "mod.json";
        std::string text;
        FILE* f = std::fopen(mj.string().c_str(), "rb");
        if (!f) return "no mod.json for " + st.currentMod;
        {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            std::fclose(f);
        }
        std::string setDef = McpGetStr(args, "default");
        if (setDef.empty()) setDef = McpGetStr(args, "set_default");
        if (!setDef.empty()) {
            size_t dp = text.find("\"default_story\"");
            if (dp != std::string::npos) {
                size_t c = text.find(':', dp);
                size_t q1 = (c != std::string::npos) ? text.find('"', c + 1) : std::string::npos;
                size_t q2 = (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
                if (q1 != std::string::npos && q2 != std::string::npos) {
                    text.replace(q1 + 1, q2 - q1 - 1, setDef);
                    f = std::fopen(mj.string().c_str(), "wb");
                    if (f) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
                }
            }
        }
        std::string defaultStory;
        {
            size_t dp = text.find("\"default_story\"");
            if (dp != std::string::npos) {
                size_t c = text.find(':', dp);
                size_t q1 = (c != std::string::npos) ? text.find('"', c + 1) : std::string::npos;
                if (q1 != std::string::npos) {
                    size_t q2 = text.find('"', q1 + 1);
                    if (q2 != std::string::npos) defaultStory = text.substr(q1 + 1, q2 - q1 - 1);
                }
            }
        }
        out = "mod: " + st.currentMod + "  default_story: " + (defaultStory.empty() ? std::string("(none)") : defaultStory) + "\n";
        size_t sp = text.find("\"stories\"");
        if (sp != std::string::npos) {
            size_t p = text.find('[', sp);
            while (p != std::string::npos && p < text.size() && text[p] != ']') {
                size_t ob = text.find('{', p);
                if (ob == std::string::npos) break;
                int depth = 0;
                size_t q = ob;
                for (; q < text.size(); ++q) {
                    if (text[q] == '{') depth++;
                    else if (text[q] == '}') { depth--; if (depth == 0) { q++; break; } }
                }
                std::string obj = text.substr(ob, q - ob);
                auto field = [&](const char* key) -> std::string {
                    std::string needle = std::string("\"") + key + "\"";
                    size_t k = obj.find(needle);
                    if (k == std::string::npos) return "";
                    size_t c = obj.find(':', k + needle.size());
                    if (c == std::string::npos) return "";
                    size_t q1 = obj.find('"', c + 1);
                    if (q1 == std::string::npos) return "";
                    size_t q2 = obj.find('"', q1 + 1);
                    if (q2 == std::string::npos) return "";
                    return obj.substr(q1 + 1, q2 - q1 - 1);
                };
                std::string sid = field("id"), stitle = field("title"), sstart = field("start_map"), schar = field("character");
                out += "  " + sid + " - " + stitle + " character=" + schar + " start_map=" + sstart;
                if (sid == defaultStory) out += " [default]";
                out += "\n";
                p = q;
            }
        }
    } else if (name == "save_target") {
        if (McpHasKey(args, "dir") || McpHasKey(args, "path") || McpHasKey(args, "sync_to")) {
            std::string d = McpGetStr(args, "dir");
            if (d.empty()) d = McpGetStr(args, "path");
            if (d.empty()) d = McpGetStr(args, "sync_to");
            std::snprintf(st.syncToDir, sizeof(st.syncToDir), "%s", d.c_str());
        }
        std::error_code ec;
        fs::path modDir = fs::absolute(fs::path("mods") / st.currentMod, ec);
        out = "mod_dir: " + modDir.string() + "\n";
        out += "map: " + st.currentMap + "\n";
        out += "sync_to: " + std::string(st.syncToDir[0] ? st.syncToDir : "(none)") + "\n";
        out += "backups: " + (fs::path("mods") / st.currentMod / ".editor_backups").string() + "\n";
    } else if (name == "play") {
        if (st.openModMesh >= 0) SaveOpenModMesh(st);
        SaveModObjects(st);
        std::string mode = McpGetStr(args, "mode");
        if (mode.empty()) mode = "mod";
        char* basePath = SDL_GetBasePath();
        std::string exePath = basePath ? (std::string(basePath) + "SilentHillPC.exe") : "SilentHillPC.exe";
        if (basePath) SDL_free(basePath);
        char cmd[768];
        if (mode == "test" || mode == "here") {
            float sx = (float)McpGetNum(args, "x", st.camPos[0]);
            float sy = (float)McpGetNum(args, "y", 0.0);
            float sz = (float)McpGetNum(args, "z", st.camPos[2]);
            if (!McpHasKey(args, "x") && st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                sx = st.objects[st.selectedIdx].pos[0];
                sy = st.objects[st.selectedIdx].pos[1];
                sz = st.objects[st.selectedIdx].pos[2];
            }
            std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s --map %s --spawn %.2f %.2f %.2f",
                          exePath.c_str(), st.currentMod.c_str(), st.currentMap.c_str(), sx, sy, sz);
        } else {
            std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s", exePath.c_str(), st.currentMod.c_str());
        }
        std::system(cmd);
        out = std::string("launched: ") + cmd;
    } else if (name == "set_view_options") {
        auto opt = [&](const char* key, bool& field) {
            if (!McpHasKey(args, key)) return;
            field = McpGetFlag(args, key, field);
        };
        opt("grid", st.showGrid);
        opt("ground", st.showGround);
        opt("wireframe", st.showWireframe);
        opt("models", st.showModels);
        opt("collision", st.showCollision);
        opt("cameras", st.showCameras);
        opt("billboards", st.showBillboards);
        opt("rooms", st.showRooms);
        opt("world_objects", st.showWorldObjects);
        opt("spawns", st.showSpawns);
        opt("doors", st.showDoors);
        opt("events", st.showEvents);
        opt("map_points", st.showMapPoints);
        opt("fog_preview", st.weatherFog);
        opt("fog", st.weatherFog);
        opt("cam_pip", st.showCamPiP);
        opt("uv_editor", st.showUvEditor);
        if (McpHasKey(args, "weather_mode")) st.weatherMode = (int)McpGetNum(args, "weather_mode", st.weatherMode);
        if (McpHasKey(args, "fog_start")) st.fogStart = (float)McpGetNum(args, "fog_start", st.fogStart);
        if (McpHasKey(args, "fog_end")) st.fogEnd = (float)McpGetNum(args, "fog_end", st.fogEnd);
        if (McpHasKey(args, "ambient")) st.ambientLight = (float)McpGetNum(args, "ambient", st.ambientLight);
        char buf[256];
        std::snprintf(buf, sizeof(buf), "grid=%d ground=%d wire=%d models=%d collision=%d cameras=%d billboards=%d rooms=%d world=%d spawns=%d doors=%d events=%d points=%d fog=%d weather=%d\n",
                      (int)st.showGrid, (int)st.showGround, (int)st.showWireframe, (int)st.showModels, (int)st.showCollision,
                      (int)st.showCameras, (int)st.showBillboards, (int)st.showRooms, (int)st.showWorldObjects,
                      (int)st.showSpawns, (int)st.showDoors, (int)st.showEvents, (int)st.showMapPoints, (int)st.weatherFog, st.weatherMode);
        out = buf;
    } else if (name == "snap") {
        if (McpHasKey(args, "grid")) st.snapGrid = McpGetFlag(args, "grid", st.snapGrid);
        if (McpHasKey(args, "geo")) st.snapGeo = McpGetFlag(args, "geo", st.snapGeo);
        if (McpHasKey(args, "step")) st.snapStep = (float)McpGetNum(args, "step", st.snapStep);
        if (McpHasKey(args, "to_vert")) st.snapToVert = McpGetFlag(args, "to_vert", st.snapToVert);
        char buf[128];
        std::snprintf(buf, sizeof(buf), "snap grid=%d geo=%d step=%.2f to_vert=%d\n", (int)st.snapGrid, (int)st.snapGeo, st.snapStep, (int)st.snapToVert);
        out = buf;
    } else if (name == "set_tool") {
        std::string tn = McpGetStr(args, "tool");
        if (tn.empty()) tn = McpGetStr(args, "name");
        if (!tn.empty()) {
            ToolKind tk;
            if (!McpToolFromName(tn, tk)) return "unknown tool: " + tn;
            st.tool = tk;
            st.toolPoints.clear();
        }
        std::string gn = McpGetStr(args, "gizmo");
        if (!gn.empty()) {
            std::string g = McpLowerAlnum(gn);
            if (g == "select") st.gizmo = GizmoMode::Select;
            else if (g == "move" || g == "translate") st.gizmo = GizmoMode::Move;
            else if (g == "rotate") st.gizmo = GizmoMode::Rotate;
            else if (g == "scale") st.gizmo = GizmoMode::Scale;
            else return "unknown gizmo: " + gn;
        }
        std::string pn = McpGetStr(args, "part");
        if (!pn.empty()) {
            std::string p = McpLowerAlnum(pn);
            if (p == "object") st.part = PartMode::Object;
            else if (p == "points" || p == "point") st.part = PartMode::Points;
            else if (p == "edges" || p == "edge") st.part = PartMode::Edges;
            else if (p == "faces" || p == "face") st.part = PartMode::Faces;
            else return "unknown part: " + pn;
        }
        out = std::string("tool=") + McpToolName(st.tool) + " gizmo=" + McpGizmoName(st.gizmo) + " part=" + McpPartName(st.part);
    } else if (name == "camera_view") {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "pos=(%.2f, %.2f, %.2f) yaw=%.1f pitch=%.1f fov=%.1f speed=%.1f\n",
                      st.camPos[0], st.camPos[1], st.camPos[2], st.camYaw * 180.0f / 3.14159265f,
                      st.camPitch * 180.0f / 3.14159265f, st.camFov, st.camSpeed);
        out = buf;
    } else if (name == "list_game_cameras") {
        char line[320];
        std::snprintf(line, sizeof(line), "game camera zones: %zu\n", st.camZones.size());
        out = line;
        for (int i = 0; i < (int)st.camZones.size(); ++i) {
            const auto& z = st.camZones[i];
            std::snprintf(line, sizeof(line), "%d: type=%s sw=(%.1f, %.1f)-(%.1f, %.1f) rd=(%.1f, %.1f)-(%.1f, %.1f)%s\n",
                          i, z.camType.c_str(), z.swMinX, z.swMinZ, z.swMaxX, z.swMaxZ,
                          z.rdMinX, z.rdMinZ, z.rdMaxX, z.rdMaxZ, (i == st.selectedCamZone) ? " [selected]" : "");
            out += line;
        }
        for (const auto& o : st.objects) {
            if (o.kind != "camera") continue;
            std::snprintf(line, sizeof(line), "mod camera: %s pos=(%.2f, %.2f, %.2f) half=(%.2f, %.2f) rot=(%.1f, %.1f, %.1f)\n",
                          o.id.c_str(), o.pos[0], o.pos[1], o.pos[2], o.scale[0], o.scale[2], o.rot[0], o.rot[1], o.rot[2]);
            out += line;
        }
    } else if (name == "copy_game_camera") {
        int zi = (int)McpGetNum(args, "index", (double)(st.selectedCamZone >= 0 ? st.selectedCamZone : 0));
        if (zi < 0 || zi >= (int)st.camZones.size()) return "zone index out of range (see list_game_cameras)";
        const auto& z = st.camZones[zi];
        EditorObject o;
        o.kind = "camera";
        o.id = McpGetStr(args, "id");
        if (o.id.empty()) o.id = McpUniqueId(st, "cam");
        else if (McpFindObject(st, o.id) >= 0) return "id already exists: " + o.id;
        o.pos[0] = (z.swMinX + z.swMaxX) * 0.5f;
        o.pos[1] = 0.0f;
        o.pos[2] = (z.swMinZ + z.swMaxZ) * 0.5f;
        o.scale[0] = std::max(0.5f, (z.swMaxX - z.swMinX) * 0.5f);
        o.scale[1] = 2.0f;
        o.scale[2] = std::max(0.5f, (z.swMaxZ - z.swMinZ) * 0.5f);
        PushUndo(st);
        st.objects.push_back(o);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        out = "copied game zone " + std::to_string(zi) + " to camera " + o.id;
    } else if (name == "set_camera_zone") {
        if (McpHasKey(args, "index") && !McpHasKey(args, "id")) {
            int zi = (int)McpGetNum(args, "index", -1.0);
            if (zi < 0 || zi >= (int)st.camZones.size()) return "zone index out of range";
            auto& z = st.camZones[zi];
            if (McpHasKey(args, "sw_min_x")) z.swMinX = (float)McpGetNum(args, "sw_min_x", z.swMinX);
            if (McpHasKey(args, "sw_max_x")) z.swMaxX = (float)McpGetNum(args, "sw_max_x", z.swMaxX);
            if (McpHasKey(args, "sw_min_z")) z.swMinZ = (float)McpGetNum(args, "sw_min_z", z.swMinZ);
            if (McpHasKey(args, "sw_max_z")) z.swMaxZ = (float)McpGetNum(args, "sw_max_z", z.swMaxZ);
            if (McpHasKey(args, "rd_min_x")) z.rdMinX = (float)McpGetNum(args, "rd_min_x", z.rdMinX);
            if (McpHasKey(args, "rd_max_x")) z.rdMaxX = (float)McpGetNum(args, "rd_max_x", z.rdMaxX);
            if (McpHasKey(args, "rd_min_z")) z.rdMinZ = (float)McpGetNum(args, "rd_min_z", z.rdMinZ);
            if (McpHasKey(args, "rd_max_z")) z.rdMaxZ = (float)McpGetNum(args, "rd_max_z", z.rdMaxZ);
            if (McpHasKey(args, "cam_type")) z.camType = McpGetStr(args, "cam_type");
            st.selectedCamZone = zi;
            out = "edited game zone " + std::to_string(zi) + " (in-memory, from vc_road_data.h)";
        } else {
            std::string id = McpGetStr(args, "id");
            int fi = McpFindObject(st, id);
            if (fi < 0) return "not found: " + id;
            if (st.objects[fi].kind != "camera") return id + " is not a camera";
            EditorObject& o = st.objects[fi];
            PushUndo(st);
            float pos[3] = {o.pos[0], o.pos[1], o.pos[2]};
            if (McpGetFloat3(args, "pos", "x", "y", "z", pos)) { o.pos[0] = pos[0]; o.pos[1] = pos[1]; o.pos[2] = pos[2]; }
            float rot[3] = {o.rot[0], o.rot[1], o.rot[2]};
            if (McpGetFloat3(args, "rot", "rot_x", "rot_y", "rot_z", rot)) { o.rot[0] = rot[0]; o.rot[1] = rot[1]; o.rot[2] = rot[2]; }
            if (McpHasKey(args, "yaw")) o.rot[1] = (float)McpGetNum(args, "yaw", o.rot[1]);
            float sc[3] = {o.scale[0], o.scale[1], o.scale[2]};
            if (McpGetFloat3(args, "scale", "scale_x", "scale_y", "scale_z", sc)) { o.scale[0] = sc[0]; o.scale[1] = sc[1]; o.scale[2] = sc[2]; }
            std::string sv = McpGetStr(args, "scale");
            if (!sv.empty() && (sv[0] == '-' || sv[0] == '+' || sv[0] == '.' || (sv[0] >= '0' && sv[0] <= '9'))) {
                float u = (float)std::atof(sv.c_str());
                o.scale[0] = o.scale[1] = o.scale[2] = u;
            }
            if (McpHasKey(args, "half_x")) o.scale[0] = (float)McpGetNum(args, "half_x", o.scale[0]);
            if (McpHasKey(args, "half_z")) o.scale[2] = (float)McpGetNum(args, "half_z", o.scale[2]);
            st.unsaved = true;
            out = "set camera zone " + o.id;
        }
    } else if (name == "look_through" || name == "preview_camera") {
        std::string id = McpGetStr(args, "id");
        int fi = -1;
        if (!id.empty()) {
            fi = McpFindObject(st, id);
            if (fi < 0) return "not found: " + id;
            if (st.objects[fi].kind != "camera") return id + " is not a camera";
        } else if (!McpHasKey(args, "index") && st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size() &&
                   st.objects[st.selectedIdx].kind == "camera") {
            fi = st.selectedIdx;
        }
        if (fi >= 0) {
            const auto& co = st.objects[fi];
            st.camPos[0] = co.pos[0];
            st.camPos[1] = co.pos[1] + 1.6f;
            st.camPos[2] = co.pos[2];
            st.camYaw = co.rot[1] * 3.14159265f / 180.0f;
            st.camPitch = -co.rot[0] * 3.14159265f / 180.0f;
            if (McpHasKey(args, "fov")) st.camFov = (float)McpGetNum(args, "fov", st.camFov);
            st.selectedIdx = fi;
            st.multiSelected.clear();
            st.selectedCamZone = -1;
            out = "looking through " + co.id;
        } else {
            int zi = (int)McpGetNum(args, "index", (double)st.selectedCamZone);
            if (zi < 0 || zi >= (int)st.camZones.size()) {
                for (int i = 0; i < (int)st.objects.size(); ++i) {
                    if (st.objects[i].kind != "camera") continue;
                    const auto& co = st.objects[i];
                    st.camPos[0] = co.pos[0]; st.camPos[1] = co.pos[1] + 1.6f; st.camPos[2] = co.pos[2];
                    st.camYaw = co.rot[1] * 3.14159265f / 180.0f;
                    st.camPitch = -co.rot[0] * 3.14159265f / 180.0f;
                    st.selectedIdx = i;
                    st.multiSelected.clear();
                    st.selectedCamZone = -1;
                    out = "looking through " + co.id;
                    break;
                }
                if (out.empty()) return "no camera objects or zones on this map";
            } else {
                const auto& z = st.camZones[zi];
                st.camPos[0] = (z.swMinX + z.swMaxX) * 0.5f;
                st.camPos[1] = 18.0f;
                st.camPos[2] = (z.swMinZ + z.swMaxZ) * 0.5f + 18.0f;
                st.camPitch = -0.65f;
                st.camYaw = 0.0f;
                st.selectedCamZone = zi;
                st.selectedIdx = -1;
                st.multiSelected.clear();
                out = "flew to game zone " + std::to_string(zi);
            }
        }
    } else if (name == "check_cameras") {
        int nObj = 0;
        std::string issues;
        for (const auto& o : st.objects) {
            if (o.kind != "camera") continue;
            nObj++;
            if (std::fabs(o.scale[0]) < 0.5f || std::fabs(o.scale[2]) < 0.5f)
                issues += "- " + o.id + ": half-size smaller than 0.5 (runtime clamps to 0.5)\n";
        }
        int nZone = (int)st.camZones.size();
        out = "mod camera objects: " + std::to_string(nObj) + ", game camera zones: " + std::to_string(nZone) + "\n";
        if (nObj == 0 && nZone == 0) out += "- no cameras on this map\n";
        if (!issues.empty()) out += issues;
        else out += "no issues\n";
    } else if (name == "camera_tool") {
        if (McpHasKey(args, "x") || McpHasKey(args, "y") || McpHasKey(args, "z")) {
            st.camPos[0] = (float)McpGetNum(args, "x", st.camPos[0]);
            st.camPos[1] = (float)McpGetNum(args, "y", st.camPos[1]);
            st.camPos[2] = (float)McpGetNum(args, "z", st.camPos[2]);
        }
        st.tool = ToolKind::CameraZone;
        st.toolPoints.clear();
        out = "camera tool active (use add_camera to place a camera object)";
    } else if (name == "mesh_get") {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "mesh=%s open=%d verts=%zu tris=%zu selected_face=%d selected_faces=%zu\n",
                      st.loadedMeshName.empty() ? "(none)" : st.loadedMeshName.c_str(), st.openModMesh,
                      st.loadedMeshVerts.size(), st.loadedMeshTris.size(), st.selectedTriIdx, st.selectedFaces.size());
        out = buf;
        if (McpGetFlag(args, "faces", false)) {
            int limit = (int)McpGetNum(args, "limit", 100.0);
            for (int i = 0; i < (int)st.loadedMeshTris.size() && i < limit; ++i) {
                const auto& t = st.loadedMeshTris[i];
                std::snprintf(buf, sizeof(buf), "  f%d: v=(%u,%u,%u) uv=(%.2f,%.2f %.2f,%.2f %.2f,%.2f) tex=%s\n",
                              i, t.i0, t.i1, t.i2, t.u0, t.v0, t.u1, t.v1, t.u2, t.v2, TexKeyForId(st, t.texId).c_str());
                out += buf;
            }
        }
        if (McpGetFlag(args, "verts", false)) {
            int limit = (int)McpGetNum(args, "limit", 100.0);
            for (int i = 0; i < (int)st.loadedMeshVerts.size() && i < limit; ++i) {
                const auto& v = st.loadedMeshVerts[i];
                std::snprintf(buf, sizeof(buf), "  v%d: (%.3f, %.3f, %.3f)\n", i, v.x, v.y, v.z);
                out += buf;
            }
        }
    } else if (name == "mesh_edit") {
        std::string nm = McpGetStr(args, "name");
        if (!nm.empty()) {
            ScanModMeshes(st);
            bool ok = false;
            for (int i = 0; i < (int)st.modMeshes.size(); ++i)
                if (st.modMeshes[i].name == nm) { ok = OpenModMesh(st, i); break; }
            if (!ok) return "mesh not found: " + nm;
        }
        if (McpHasKey(args, "face")) {
            int f = (int)McpGetNum(args, "face", -1.0);
            if (f < -1 || f >= (int)st.loadedMeshTris.size()) return "face out of range";
            st.selectedTriIdx = f;
            st.selectedFaces.clear();
            if (f >= 0) st.selectedFaces.push_back(f);
        }
        std::string op = McpGetStr(args, "op");
        if (!op.empty()) {
            out = DoMeshOp(st, op);
        } else {
            float dx = (float)McpGetNum(args, "dx", 0.0), dy = (float)McpGetNum(args, "dy", 0.0), dz = (float)McpGetNum(args, "dz", 0.0);
            if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
                std::vector<int> faces = SelectedFaceIndices(st);
                if (faces.empty()) return "no face selected";
                PushUndo(st);
                std::set<u32> vids;
                for (int fi : faces) {
                    const auto& t = st.loadedMeshTris[fi];
                    vids.insert(t.i0); vids.insert(t.i1); vids.insert(t.i2);
                }
                for (u32 vi : vids) {
                    if (vi < st.loadedMeshVerts.size()) {
                        st.loadedMeshVerts[vi].x += dx;
                        st.loadedMeshVerts[vi].y += dy;
                        st.loadedMeshVerts[vi].z += dz;
                    }
                }
                st.unsaved = true;
                out = "moved " + std::to_string(vids.size()) + " vertex(es)";
            } else {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "mesh=%s verts=%zu tris=%zu selected_face=%d",
                              st.loadedMeshName.empty() ? "(none)" : st.loadedMeshName.c_str(),
                              st.loadedMeshVerts.size(), st.loadedMeshTris.size(), st.selectedTriIdx);
                out = buf;
            }
        }
    } else if (name == "mesh_from_model") {
        std::string idArg = McpGetStr(args, "id");
        int fi = -1;
        std::string key;
        if (!idArg.empty()) {
            fi = McpFindObject(st, idArg);
            if (fi < 0) return "not found: " + idArg;
            key = st.objects[fi].id;
        } else {
            key = McpGetStr(args, "model");
            if (key.empty()) key = McpGetStr(args, "name");
        }
        if (key.empty()) return "missing id (object) or model (name)";
        EnsureModelMeshCached(st, key);
        auto it = st.modelMeshCache.find(key);
        if (it == st.modelMeshCache.end() || it->second.tris.empty()) return "no geometry for " + key;
        EditorState::ModMesh mm;
        mm.name = McpGetStr(args, "as");
        if (mm.name.empty()) mm.name = McpGetStr(args, "mesh");
        if (mm.name.empty()) mm.name = McpSanitizeName(key + "_mesh");
        mm.verts = it->second.verts;
        mm.tris = it->second.tris;
        SaveModMesh(st, mm);
        ScanModMeshes(st);
        std::string res = "mesh " + mm.name + " (" + std::to_string(mm.verts.size()) + " verts, " + std::to_string(mm.tris.size()) + " tris)";
        if (fi >= 0 && McpGetFlag(args, "replace", false)) {
            PushUndo(st);
            st.objects[fi].kind = "mesh";
            st.objects[fi].id = mm.name;
            st.objects[fi].rot[0] = st.objects[fi].rot[1] = st.objects[fi].rot[2] = 0.0f;
            st.objects[fi].scale[0] = st.objects[fi].scale[1] = st.objects[fi].scale[2] = 1.0f;
            st.unsaved = true;
            res += ", object " + std::to_string(fi) + " replaced";
        }
        out = res;
    } else if (name == "mesh_clip") {
        std::string axis = McpGetStr(args, "axis");
        int ax = (axis == "y") ? 1 : ((axis == "z") ? 2 : 0);
        if (!McpHasKey(args, "value")) return "missing value (plane coordinate)";
        float val = (float)McpGetNum(args, "value", 0.0);
        bool keepGreater = McpGetFlag(args, "keep_greater", false);
        std::string keep = McpGetStr(args, "keep");
        if (keep == "greater" || keep == "above" || keep == "gt") keepGreater = true;
        bool useSelection = !McpGetFlag(args, "all", false) && !SelectedFaceIndices(st).empty();
        std::vector<int> faces = useSelection ? SelectedFaceIndices(st) : std::vector<int>();
        if (!useSelection) {
            faces.resize(st.loadedMeshTris.size());
            for (int i = 0; i < (int)faces.size(); ++i) faces[i] = i;
        }
        PushUndo(st);
        std::vector<int> del;
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            const auto& t = st.loadedMeshTris[fi];
            const auto& a = st.loadedMeshVerts[t.i0];
            const auto& b = st.loadedMeshVerts[t.i1];
            const auto& c = st.loadedMeshVerts[t.i2];
            float coord = ax == 0 ? (a.x + b.x + c.x) / 3.0f : (ax == 1 ? (a.y + b.y + c.y) / 3.0f : (a.z + b.z + c.z) / 3.0f);
            bool remove = keepGreater ? (coord < val) : (coord > val);
            if (remove) del.push_back(fi);
        }
        std::sort(del.begin(), del.end(), std::greater<int>());
        for (int fi : del) st.loadedMeshTris.erase(st.loadedMeshTris.begin() + fi);
        st.selectedTriIdx = -1;
        st.selectedFaces.clear();
        st.unsaved = true;
        out = "clipped " + std::to_string(del.size()) + " face(s) on " + std::string(ax == 0 ? "x" : (ax == 1 ? "y" : "z")) +
              (keepGreater ? " < " : " > ") + std::to_string(val);
    } else if (name == "make_unique") {
        std::string id = McpGetStr(args, "id");
        if (id.empty()) id = McpGetStr(args, "name");
        int fi = McpFindObject(st, id);
        if (fi < 0) return "not found: " + id;
        EditorState::ModMesh src;
        if (!LoadModMesh(st, id, src)) return "mesh file not found: " + id;
        std::string newName = McpGetStr(args, "as");
        if (newName.empty()) {
            for (int n = 1; n < 10000; ++n) {
                std::string cand = id + "_u" + std::to_string(n);
                std::error_code ec;
                if (!fs::exists(fs::path("mods") / st.currentMod / "meshes" / (cand + ".mesh.json"), ec)) { newName = cand; break; }
            }
        }
        if (newName.empty()) return "could not pick a unique mesh name";
        EditorState::ModMesh dst = src;
        dst.name = newName;
        SaveModMesh(st, dst);
        ScanModMeshes(st);
        PushUndo(st);
        st.objects[fi].id = newName;
        st.unsaved = true;
        out = "mesh object " + id + " -> " + newName + " (" + std::to_string(dst.verts.size()) + " verts, " + std::to_string(dst.tris.size()) + " tris)";
    } else if (name == "collision_from_model") {
        std::string id = McpGetStr(args, "id");
        int fi = McpFindObject(st, id);
        if (fi < 0) return "not found: " + id;
        const EditorObject o = st.objects[fi];
        EnsureModelMeshCached(st, o.id);
        auto it = st.modelMeshCache.find(o.id);
        if (it == st.modelMeshCache.end() || it->second.tris.empty()) return "no geometry for " + o.id;
        float cy = std::cos(o.rot[1] * 3.14159265f / 180.0f), sy = std::sin(o.rot[1] * 3.14159265f / 180.0f);
        std::vector<EditorState::MeshVert> wv;
        wv.reserve(it->second.verts.size());
        for (const auto& v : it->second.verts) {
            float x = v.x * o.scale[0], y = v.y * o.scale[1], z = v.z * o.scale[2];
            float rx = x * cy + z * sy;
            float rz = -x * sy + z * cy;
            wv.push_back({rx + o.pos[0], y + o.pos[1], rz + o.pos[2]});
        }
        int maxFaces = (int)McpGetNum(args, "max_faces", 200.0);
        int created = McpCollisionFromGeometry(st, wv, it->second.tris, maxFaces);
        out = "created " + std::to_string(created) + " collision object(s) from " + o.id;
    } else {
        out = "unknown tool: " + name;
    }
    return out;
}

static void McpHandleClient(EditorState& st, SOCKET c) {
    char buf[16384];
    int n = recv(c, buf, sizeof(buf) - 1, 0);
    if (n <= 0) return;
    buf[n] = '\0';
    std::string req(buf, (size_t)n);
    size_t hdrEnd = req.find("\r\n\r\n");
    std::string body = (hdrEnd != std::string::npos) ? req.substr(hdrEnd + 4) : std::string();
    size_t clPos = req.find("Content-Length:");
    if (clPos == std::string::npos) clPos = req.find("content-length:");
    size_t contentLen = (clPos != std::string::npos) ? (size_t)std::atol(req.c_str() + clPos + 15) : 0;
    while (body.size() < contentLen) {
        int m = recv(c, buf, sizeof(buf) - 1, 0);
        if (m <= 0) break;
        body.append(buf, (size_t)m);
    }

    if (req.compare(0, 3, "GET") == 0) {
        std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nSilent Hill Editor MCP: POST JSON-RPC to /mcp\n";
        send(c, resp.c_str(), (int)resp.size(), 0);
        return;
    }

    std::string method = McpGetStr(body, "method");
    std::string id = McpGetId(body);
    bool notification = (body.find("\"id\"") == std::string::npos);

    if (method == "notifications/initialized" || method == "notifications/cancelled" ||
        (notification && !method.empty() && method.rfind("notifications/", 0) == 0)) {
        std::string resp = "HTTP/1.1 202 Accepted\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send(c, resp.c_str(), (int)resp.size(), 0);
        return;
    }

    std::string respBody;
    std::string idJson = id.empty() ? "null" : id;
    if (method == "initialize") {
        std::string proto = McpGetStr(body, "protocolVersion");
        if (proto.empty()) proto = "2025-03-26";
        respBody = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson +
                   ",\"result\":{\"protocolVersion\":\"" + proto +
                   "\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"silent-hill-editor\",\"version\":\"1.0\"}}}";
    } else if (method == "ping") {
        respBody = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":{}}";
    } else if (method == "tools/list") {
        respBody = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":{\"tools\":["
            "{\"name\":\"get_scene\",\"description\":\"Current map, mod, objects and selection\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_objects\",\"description\":\"List the mod's objects on the map\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"place\",\"description\":\"Place an object (kind: model|mesh|floor|wall|camera|room|weather|event|spawn|pickup|door) at x,y,z. Optional fields: rot=[rx,ry,rz]/rot_x/rot_y/rot_z, scale=[sx,sy,sz]/scale_x/y/z or a number, chara, state, item, text, flag, activation (enter|action|load), once (0/1), room, weather_kind, group, target_map, target_point, target_pos=[x,y,z]/target_x/y/z, has_target_pos, slope_x, slope_z, visible, locked\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\"},\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"move\",\"description\":\"Move an object by id (or the selection) by dx,dy,dz\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"dx\":{\"type\":\"number\"},\"dy\":{\"type\":\"number\"},\"dz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"select\",\"description\":\"Select an object by id\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}}}},"
            "{\"name\":\"delete\",\"description\":\"Delete an object by id (or the selection)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}}}},"
            "{\"name\":\"save\",\"description\":\"Save the mod (objects and open mesh)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"undo\",\"description\":\"Undo\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"redo\",\"description\":\"Redo\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"open_map\",\"description\":\"Open a map by name (e.g. map0_s00)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"map\":{\"type\":\"string\"}}}},"
            "{\"name\":\"set_camera\",\"description\":\"Set the editor camera position\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"command\",\"description\":\"Run a console command (try 'help')\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"line\":{\"type\":\"string\"}}}},"
            "{\"name\":\"list_maps\",\"description\":\"List all 43 map names\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_meshes\",\"description\":\"List the mod's editable mesh files\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"mesh_new\",\"description\":\"Create and open a new empty mod mesh\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}}}},"
            "{\"name\":\"mesh_open\",\"description\":\"Open a mod mesh for editing\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}}}},"
            "{\"name\":\"mesh_save\",\"description\":\"Save the open mod mesh\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"mesh_add\",\"description\":\"Add a primitive to the open mesh (shape: quad|box|stairs|wall) at x,y,z\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"shape\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"mesh_op\",\"description\":\"Mesh operation: flip, delete, duplicate, mirror_x, mirror_y, mirror_z, subdivide, weld, uv_fit, uv_turn, uv_mirror_u, uv_mirror_v, uv_half, uv_double, select_all, select_none\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\"},\"face\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_object\",\"description\":\"Set a field of an object by id (x, y, z, yaw, rot_x, rot_y, rot_z, scale, scale_x, scale_y, scale_z, room, weather_kind, group, chara, state, flag, text, item, activation, target_map, target_point, target_x, target_y, target_z, has_target_pos, slope_x, slope_z, once, visible, locked)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"field\":{\"type\":\"string\"},\"value\":{}}}},"
            "{\"name\":\"ground_at\",\"description\":\"Ground height of the map mesh at x,z\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_cameras\",\"description\":\"List map camera zones and mod camera objects\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"collision_from_faces\",\"description\":\"Create floor/wall collision objects from the mesh faces (all=1 for every face)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"all\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_brush\",\"description\":\"Load a TIM as the texture brush\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"tim\":{\"type\":\"string\"}}}},"
            "{\"name\":\"list_tims\",\"description\":\"List TIM assets (optional filter)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\"}}}},"
            "{\"name\":\"screenshot\",\"description\":\"Save a screenshot of the editor view to mods/<mod>/.editor_work/screenshot.tga\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_charas\",\"description\":\"List the character names a spawn object accepts (with default AI state)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_models\",\"description\":\"List model names of the map area (for place kind=model id=NAME); args: map, filter, limit\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"map\":{\"type\":\"string\"},\"filter\":{\"type\":\"string\"},\"limit\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_map_spawns\",\"description\":\"List the game map's own character spawns (index, chara, x,z, rot, group, difficulty)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_map_points\",\"description\":\"List the game map's own map points (index, x,z, trigger params)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_map_events\",\"description\":\"List the game map's own events (index, kind, label, pos, target, flags)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"batch\",\"description\":\"Run several tool calls in one call. ops = ';' separated 'tool key=value key=value', values may be quoted: place kind=spawn id=g1 x=1 y=0 z=2 chara=Groaner; set_object id=g1 field=state value=3; save\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"ops\":{\"type\":\"string\"}}}},"
            "{\"name\":\"validate_map\",\"description\":\"Check the mod's objects of this map for issues (doors, spawns, events, pickups, models)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"duplicate\",\"description\":\"Duplicate object(s) by id/ids or selection with optional dx,dy,dz offset (default dx=1)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"dx\":{\"type\":\"number\"},\"dy\":{\"type\":\"number\"},\"dz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"copy\",\"description\":\"Copy (or cut=1) object(s) by id/ids or selection into the clipboard\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"cut\":{\"type\":\"number\"}}}},"
            "{\"name\":\"paste\",\"description\":\"Paste clipboard objects at x,y,z or the 3D cursor/camera with optional dx,dy,dz\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"},\"dx\":{\"type\":\"number\"},\"dy\":{\"type\":\"number\"},\"dz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"translate\",\"description\":\"Move object(s) by id/ids or selection by dx,dy,dz (alias of move, also accepts x,y,z as deltas)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"dx\":{\"type\":\"number\"},\"dy\":{\"type\":\"number\"},\"dz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"rotate\",\"description\":\"Rotate object(s) by deg around axis x|y|z (default y) by id/ids or selection\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"axis\":{\"type\":\"string\"},\"deg\":{\"type\":\"number\"}}}},"
            "{\"name\":\"scale\",\"description\":\"Scale object(s) by factor or sx/sy/sz or scale=[x,y,z] (set=1 to set absolute) by id/ids or selection\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"factor\":{\"type\":\"number\"},\"sx\":{\"type\":\"number\"},\"sy\":{\"type\":\"number\"},\"sz\":{\"type\":\"number\"},\"set\":{\"type\":\"number\"}}}},"
            "{\"name\":\"mirror\",\"description\":\"Mirror object(s) across axis x|y|z (default x) about pivot (default 0)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"axis\":{\"type\":\"string\"},\"pivot\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_transform\",\"description\":\"Set absolute transform (x,y,z, rot/rot_x/y/z, yaw, scale/scale_x/y/z, target_pos) on id/ids or selection\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"get_bounds\",\"description\":\"Bounding box of object(s) by id/ids or selection (all=1 for every object)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"all\":{\"type\":\"number\"}}}},"
            "{\"name\":\"outliner\",\"description\":\"List objects grouped by kind with visibility/lock/group/room (optional kind, group filters)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\"},\"group\":{\"type\":\"string\"}}}},"
            "{\"name\":\"place_model\",\"description\":\"Place a model object (id = 8-char model name; args model, x,y,z, yaw, scale, rot)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"model\":{\"type\":\"string\"},\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"create\",\"description\":\"Create an object with kind defaults: camera|camera_zone|event|spawn|pickup|door|room|weather|floor|wall|model|mesh\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\"},\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_floor\",\"description\":\"Place a floor collision box: x,z,sx,sz or corners x0,z0,x1,z1 (optional y, slope_x, slope_z, id, room)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"},\"sx\":{\"type\":\"number\"},\"sz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_wall\",\"description\":\"Place a wall collision box: line x0,z0,x1,z1 (height, thickness) or x,z,sx,sz,height (optional id, room)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x0\":{\"type\":\"number\"},\"z0\":{\"type\":\"number\"},\"x1\":{\"type\":\"number\"},\"z1\":{\"type\":\"number\"},\"height\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_event\",\"description\":\"Place an event trigger (text, flag, activation enter|action|load, once, room, x,y,z)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_room\",\"description\":\"Place a room area box (default 10x4x10) with optional room index\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"},\"room\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_weather\",\"description\":\"Place a weather zone (default 8x4x8) with weather_kind none|rain|heavy_rain|snow|snow_rain\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"weather_kind\":{\"type\":\"string\"}}}},"
            "{\"name\":\"add_camera\",\"description\":\"Place a mod camera zone object (default half-size 6x2x6; runtime uses scale x/z as half extents)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"},\"sx\":{\"type\":\"number\"},\"sz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"add_camera_zone\",\"description\":\"Alias of add_camera (mod camera zone object)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_camera_zone\",\"description\":\"Edit a camera object by id (x,y,z, rot/yaw, scale/half_x/half_z) or a game zone in-memory by index (sw_min_x..rd_max_z, cam_type)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"number\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_game_cameras\",\"description\":\"List the map's game camera zones (bounds, type) and mod camera objects\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"copy_game_camera\",\"description\":\"Copy a game camera zone (index, default selected) into a mod camera object\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"index\":{\"type\":\"number\"},\"id\":{\"type\":\"string\"}}}},"
            "{\"name\":\"look_through\",\"description\":\"Move the editor camera to look through a camera object (id) or game zone (index)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"number\"},\"fov\":{\"type\":\"number\"}}}},"
            "{\"name\":\"preview_camera\",\"description\":\"Alias of look_through\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"index\":{\"type\":\"number\"}}}},"
            "{\"name\":\"check_cameras\",\"description\":\"Check camera objects and game zones for issues\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"camera_tool\",\"description\":\"Activate the camera zone tool and optionally move the editor camera to x,y,z\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"camera_view\",\"description\":\"Report the editor camera position, yaw/pitch (deg), fov and speed\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_pieces\",\"description\":\"List the map's world pieces (index, name, pos, vertex count, bounds, global) with optional filter\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\"}}}},"
            "{\"name\":\"hide_piece\",\"description\":\"Hide a world piece (name or substring) by creating a hidden object (hidden=0 to unhide)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"hidden\":{\"type\":\"number\"}}}},"
            "{\"name\":\"show_piece\",\"description\":\"Show a previously hidden world piece by name\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}}}},"
            "{\"name\":\"copy_into_mod\",\"description\":\"Copy a world piece (name or index) into a mod mesh and place a mesh object for it (hide_original default 1, as=mesh name)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"index\":{\"type\":\"number\"},\"as\":{\"type\":\"string\"},\"hide_original\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_markers\",\"description\":\"List mod markers plus the map's own spawns, events, points and camera zones\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"list_rooms\",\"description\":\"List detected map rooms and mod room objects\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"room\",\"description\":\"Get/set the active room filter: index or name substring (goto=1 to fly to it), none=1 to clear, list=1 to list\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"index\":{\"type\":\"number\"},\"name\":{\"type\":\"string\"},\"goto\":{\"type\":\"number\"},\"list\":{\"type\":\"number\"},\"none\":{\"type\":\"number\"}}}},"
            "{\"name\":\"raycast\",\"description\":\"Ground height at x,z (alias of ground_at, optional from_y)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"},\"from_y\":{\"type\":\"number\"}}}},"
            "{\"name\":\"eyedropper\",\"description\":\"Set the texture brush from a mesh face (face, default selected face)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"face\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_textures\",\"description\":\"List TIM textures (optional filter, limit) and the current brush\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"filter\":{\"type\":\"string\"},\"limit\":{\"type\":\"number\"}}}},"
            "{\"name\":\"list_backups\",\"description\":\"List .editor_backups folders and whether they contain the current map\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"restore_backup\",\"description\":\"Restore a backup (name, default latest) of the current map's editor_objects.json\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}}}},"
            "{\"name\":\"unused_files\",\"description\":\"List mod meshes/models/sfx/portraits/textures not referenced by maps, scripts, items, weapons or mod.json\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"mods\",\"description\":\"List mods folders with titles and mark the current mod\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"choose_mod\",\"description\":\"Switch the current mod by id (reloads objects, Lua and meshes)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}}}},"
            "{\"name\":\"choose_model\",\"description\":\"Load a model (8-char name, PLM/IPD asset name or chara name) into the model viewer\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"model\":{\"type\":\"string\"}}}},"
            "{\"name\":\"story\",\"description\":\"List stories in mod.json (default_story, id, title, character, start_map); default=ID sets default_story\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"default\":{\"type\":\"string\"}}}},"
            "{\"name\":\"save_target\",\"description\":\"Get/set the save sync target folder (dir) and report mod/map/backup paths\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"dir\":{\"type\":\"string\"}}}},"
            "{\"name\":\"play\",\"description\":\"Save and launch SilentHillPC.exe: mode=mod (Play Mod) or mode=test (Test Here at x,y,z or selected object)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\"},\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"z\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_view_options\",\"description\":\"Toggle view layers: grid, ground, wireframe, models, collision, cameras, billboards, rooms, world_objects, spawns, doors, events, map_points, fog_preview, cam_pip, uv_editor; also weather_mode, fog_start, fog_end, ambient\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"snap\",\"description\":\"Get/set snapping: grid, geo, step, to_vert\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"grid\":{\"type\":\"number\"},\"geo\":{\"type\":\"number\"},\"step\":{\"type\":\"number\"},\"to_vert\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_tool\",\"description\":\"Set editor tool (none, quad, box, plane, stairs, wallstrip, polygon, knife, paint, eyedropper, colfloor, colramp, colwall, colcorner, model, event, room, weatherzone, camerazone, measure), gizmo (select|move|rotate|scale) and part (object|points|edges|faces)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"tool\":{\"type\":\"string\"},\"gizmo\":{\"type\":\"string\"},\"part\":{\"type\":\"string\"}}}},"
            "{\"name\":\"set_number\",\"description\":\"Set a numeric field of an object (alias of set_object with key/field/value)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"field\":{\"type\":\"string\"},\"value\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_points\",\"description\":\"Set box corners x0,z0,x1,z1 (optional y0,y1) on id/ids or selection (floor, wall, room, weather, camera)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"x0\":{\"type\":\"number\"},\"z0\":{\"type\":\"number\"},\"x1\":{\"type\":\"number\"},\"z1\":{\"type\":\"number\"}}}},"
            "{\"name\":\"set_triple\",\"description\":\"Set a 3-vector field (pos|rot|scale|target_pos) on id/ids or selection; value=[x,y,z] or 'x,y,z' or x,y,z args\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"ids\":{\"type\":\"string\"},\"field\":{\"type\":\"string\"},\"value\":{}}}},"
            "{\"name\":\"finish_shape\",\"description\":\"Finalize the current multi-click tool shape from clicked points (colfloor/colwall)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"mesh_get\",\"description\":\"Info about the loaded mesh (name, verts, tris, selected face); faces=1 and/or verts=1 to dump with limit\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"faces\":{\"type\":\"number\"},\"verts\":{\"type\":\"number\"},\"limit\":{\"type\":\"number\"}}}},"
            "{\"name\":\"mesh_edit\",\"description\":\"Edit the loaded mesh: open name, select face, op (mesh_op), or move selected face vertices by dx,dy,dz\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"face\":{\"type\":\"number\"},\"op\":{\"type\":\"string\"},\"dx\":{\"type\":\"number\"},\"dy\":{\"type\":\"number\"},\"dz\":{\"type\":\"number\"}}}},"
            "{\"name\":\"mesh_from_model\",\"description\":\"Create a mod mesh from a model object (id) or model name; as=mesh name, replace=1 to convert the object to mesh kind\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"model\":{\"type\":\"string\"},\"as\":{\"type\":\"string\"},\"replace\":{\"type\":\"number\"}}}},"
            "{\"name\":\"mesh_clip\",\"description\":\"Delete mesh faces past a plane: axis x|y|z, value, keep=less|greater (keep_greater=1), all=1 for whole mesh else selected faces\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"axis\":{\"type\":\"string\"},\"value\":{\"type\":\"number\"},\"keep\":{\"type\":\"string\"},\"all\":{\"type\":\"number\"}}}},"
            "{\"name\":\"make_unique\",\"description\":\"Copy a mesh object's mesh file to a new name and repoint the object (id, as=new mesh name)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"as\":{\"type\":\"string\"}}}},"
            "{\"name\":\"collision_from_model\",\"description\":\"Create floor/wall collision objects from a placed model/mesh object's geometry (id, max_faces default 200)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"max_faces\":{\"type\":\"number\"}}}}"
            "]}}";
    } else if (method == "tools/call") {
        std::string name = McpGetStr(body, "name");
        std::string args = McpArgsObject(body);
        std::string text = McpToolCall(st, name, args);
        respBody = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson +
                   ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"" + JsonEscape(text) +
                   "\"}],\"isError\":false}}";
    } else {
        respBody = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson +
                   ",\"error\":{\"code\":-32601,\"message\":\"Method not found\"}}";
    }

    char hdr[256];
    std::snprintf(hdr, sizeof(hdr),
                  "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                  respBody.size());
    std::string resp = std::string(hdr) + respBody;
    send(c, resp.c_str(), (int)resp.size(), 0);
}

static void McpPoll(EditorState& st) {
    if (g_mcpListen == INVALID_SOCKET) return;
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(g_mcpListen, &fds);
    timeval tv = {0, 0};
    if (select(0, &fds, nullptr, nullptr, &tv) <= 0) return;
    SOCKET c = accept(g_mcpListen, nullptr, nullptr);
    if (c == INVALID_SOCKET) return;
    DWORD timeout = 400;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
    McpHandleClient(st, c);
    closesocket(c);
}

static void McpStart(void) {
    if (g_mcpListen != INVALID_SOCKET) return;
    if (!g_mcpWsa) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
        g_mcpWsa = true;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return;
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(8765);
    if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0) { closesocket(s); return; }
    if (listen(s, 4) != 0) { closesocket(s); return; }
    g_mcpListen = s;
}

static void McpStop(void) {
    if (g_mcpListen != INVALID_SOCKET) {
        closesocket(g_mcpListen);
        g_mcpListen = INVALID_SOCKET;
    }
}
#endif

#ifndef SH_QT_EDITOR
extern "C" int MapEditorPC_Run(const char* initialMap, const char* initialMod) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "[MAPEDIT] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window* window = SDL_CreateWindow(
        "Silent Hill PC - Map Editor",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1600, 900,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_MAXIMIZED
    );
    if (!window) {
        std::fprintf(stderr, "[MAPEDIT] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_GLContext gl_ctx = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl_ctx);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    ApplyEditorStyle();
    {
        ImFontConfig fcfg;
        fcfg.OversampleH = 2;
        fcfg.OversampleV = 2;
        fcfg.PixelSnapH = false;
        ImFont* uiFont = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f, &fcfg);
        if (!uiFont) {
            ImFontConfig fallback;
            fallback.SizePixels = 16.0f;
            io.Fonts->AddFontDefault(&fallback);
        }
    }
    ImGui_GL_CreateFontsTexture();

    EditorState st;
    if (initialMap && initialMap[0]) st.currentMap = initialMap;
    if (initialMod && initialMod[0]) st.currentMod = initialMod;

    LoadMapAssetsFromDisc(st);
    LoadCamZonesFromSource(st);
    LoadModObjects(st);
    ScanModMeshes(st);
#ifdef _WIN32
    McpStart();
#endif
    st.pendingLoadMap = st.currentMap;
    st.pendingLoadFrames = 2;

    bool running = true;
    Uint64 lastTicks = SDL_GetPerformanceCounter();
    bool rightMouseDown = false;

    while (running) {
        Uint64 nowTicks = SDL_GetPerformanceCounter();
        float dt = (float)(nowTicks - lastTicks) / (float)SDL_GetPerformanceFrequency();
        if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
        lastTicks = nowTicks;
        io.DeltaTime = dt;

        int winW = 0, winH = 0;
        SDL_GetWindowSize(window, &winW, &winH);
#ifdef _WIN32
        McpPoll(st);
#endif

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_MOUSEMOTION:
                    io.AddMousePosEvent((float)ev.motion.x, (float)ev.motion.y);
                    if (st.rectSelecting) {
                        st.rectEnd[0] = (float)ev.motion.x;
                        st.rectEnd[1] = (float)ev.motion.y;
                    }
                    if (st.activeGizmoAxis >= 0 && st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
                        auto& wi = st.worldInstances[st.selectedWorldIdx];
                        int a = st.activeGizmoAxis;
                        float dx = (float)ev.motion.x - st.dragStartMouse[0];
                        float dy = (float)ev.motion.y - st.dragStartMouse[1];
                        float dist = std::hypot(st.dragStartPos[0] - st.camPos[0],
                                                st.dragStartPos[1] - st.camPos[1],
                                                st.dragStartPos[2] - st.camPos[2]);
                        float sens = std::max(0.005f, dist * 0.002f);
                        float delta = ProjectGizmoDragDelta(st, a, st.dragStartPos, dx, dy, sens, winW, winH);
                        float newVal = st.dragStartPos[a] + delta;
                        if (st.snapGrid && st.snapStep > 0.0f) newVal = std::round(newVal / st.snapStep) * st.snapStep;
                        float step = newVal - wi.pos[a];
                        if (std::fabs(step) > 1e-5f) {
                            wi.pos[a] = newVal;
                            for (size_t vi = wi.vStart; vi < wi.vEnd && vi < st.loadedMeshVerts.size(); ++vi) {
                                if (a == 0) st.loadedMeshVerts[vi].x += step;
                                else if (a == 1) st.loadedMeshVerts[vi].y += step;
                                else st.loadedMeshVerts[vi].z += step;
                            }
                            wi.minB[a] += step; wi.maxB[a] += step;
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Move %s %c: %.2f", wi.name.c_str(), "XYZ"[a], newVal);
                        }
                    } else if (st.activeGizmoAxis >= 0 && st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                        auto& obj = st.objects[st.selectedIdx];
                        int a = st.activeGizmoAxis;
                        float dx = (float)ev.motion.x - st.dragStartMouse[0];
                        float dy = (float)ev.motion.y - st.dragStartMouse[1];
                        float dist = std::hypot(st.dragStartPos[0] - st.camPos[0],
                                                st.dragStartPos[1] - st.camPos[1],
                                                st.dragStartPos[2] - st.camPos[2]);
                        float sens = std::max(0.005f, dist * 0.002f);
                        float delta = ProjectGizmoDragDelta(st, a, st.dragStartPos, dx, dy, sens, winW, winH);
                        if (st.gizmo == GizmoMode::Rotate) {
                            float ang = st.dragStartPos[a] + (dx + dy) * 0.4f;
                            if (st.snapGrid) ang = std::round(ang / 15.0f) * 15.0f;
                            obj.rot[a] = ang;
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Rotate %c: %.1f deg", "XYZ"[a], ang);
                        } else if (st.gizmo == GizmoMode::Scale) {
                            float sc = std::max(0.05f, st.dragStartPos[a] + delta);
                            if (st.snapGrid) sc = std::max(0.05f, std::round(sc / 0.1f) * 0.1f);
                            obj.scale[a] = sc;
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Scale %c: %.2f", "XYZ"[a], sc);
                        } else {
                            float val = st.dragStartPos[a] + delta;
                            if (st.snapGrid && st.snapStep > 0.0f) {
                                val = std::round(val / st.snapStep) * st.snapStep;
                            }
                            st.snapMarkerValid = false;
                            if (st.snapGeo) {
                                float snapPt[3];
                                if (FindSnapCandidate(st, (float)ev.motion.x, (float)ev.motion.y, winW, winH, snapPt)) {
                                    val = snapPt[a];
                                    st.snapMarker[0] = snapPt[0];
                                    st.snapMarker[1] = snapPt[1];
                                    st.snapMarker[2] = snapPt[2];
                                    st.snapMarkerValid = true;
                                }
                            }
                            float step = val - st.dragStartPos[a];
                            if (!st.dragIndices.empty() && st.dragStartMulti.size() == st.dragIndices.size()) {
                                for (size_t k = 0; k < st.dragIndices.size(); ++k) {
                                    int idx = st.dragIndices[k];
                                    if (idx >= 0 && idx < (int)st.objects.size())
                                        st.objects[idx].pos[a] = st.dragStartMulti[k][a] + step;
                                }
                            } else {
                                obj.pos[a] = val;
                            }
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Move %c: %.2f", "XYZ"[a], val);
                        }
                        st.unsaved = true;
                    }
                    if (rightMouseDown) {
                        st.camYaw -= ev.motion.xrel * 0.004f;
                        st.camPitch -= ev.motion.yrel * 0.004f;
                        if (st.camPitch > 1.5f) st.camPitch = 1.5f;
                        if (st.camPitch < -1.5f) st.camPitch = -1.5f;
                    }
                    break;
                case SDL_MOUSEBUTTONDOWN:
                case SDL_MOUSEBUTTONUP: {
                    int btn = -1;
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        btn = 0;
                        if (ev.type == SDL_MOUSEBUTTONDOWN && !io.WantCaptureMouse &&
                            (st.tool == ToolKind::ColFloor || st.tool == ToolKind::ColWall)) {
                            float gp[3];
                            if (MouseToGround(st, (float)ev.button.x, (float)ev.button.y, winW, winH, gp)) {
                                st.toolPoints.push_back({gp[0], gp[1], gp[2]});
                                if (st.toolPoints.size() >= 2) {
                                    const auto& p0 = st.toolPoints[0];
                                    const auto& p1 = st.toolPoints[1];
                                    PushUndo(st);
                                    EditorObject o;
                                    bool isFloor = (st.tool == ToolKind::ColFloor);
                                    o.id = std::string(isFloor ? "floor_" : "wall_") + std::to_string(st.objects.size() + 1);
                                    o.kind = isFloor ? "floor" : "wall";
                                    o.pos[0] = (p0[0] + p1[0]) * 0.5f;
                                    o.pos[1] = isFloor ? -0.1f : 0.0f;
                                    o.pos[2] = (p0[2] + p1[2]) * 0.5f;
                                    o.scale[0] = std::max(0.2f, std::fabs(p1[0] - p0[0]));
                                    o.scale[1] = isFloor ? 0.1f : 2.5f;
                                    o.scale[2] = std::max(0.2f, std::fabs(p1[2] - p0[2]));
                                    st.objects.push_back(o);
                                    st.selectedIdx = (int)st.objects.size() - 1;
                                    st.unsaved = true;
                                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created %s", o.kind.c_str());
                                    st.toolPoints.clear();
                                    st.tool = ToolKind::None;
                                } else {
                                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "%s: click the opposite corner",
                                                  st.tool == ToolKind::ColFloor ? "Collision floor" : "Collision wall");
                                }
                            }
                        } else if (ev.type == SDL_MOUSEBUTTONDOWN && !io.WantCaptureMouse) {
                            int axis = PickGizmoAxis(st, (float)ev.button.x, (float)ev.button.y, winW, winH);
                            if (axis >= 0 && st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
                                PushUndo(st);
                                st.activeGizmoAxis = axis;
                                st.dragStartMouse[0] = (float)ev.button.x;
                                st.dragStartMouse[1] = (float)ev.button.y;
                                const auto& wi = st.worldInstances[st.selectedWorldIdx];
                                st.dragStartPos[0] = wi.pos[0];
                                st.dragStartPos[1] = wi.pos[1];
                                st.dragStartPos[2] = wi.pos[2];
                            } else if (axis >= 0 && st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                                PushUndo(st);
                                st.activeGizmoAxis = axis;
                                st.dragStartMouse[0] = (float)ev.button.x;
                                st.dragStartMouse[1] = (float)ev.button.y;
                                auto& selO = st.objects[st.selectedIdx];
                                const float* srcArr = (st.gizmo == GizmoMode::Rotate) ? selO.rot :
                                                      (st.gizmo == GizmoMode::Scale)  ? selO.scale : selO.pos;
                                st.dragStartPos[0] = srcArr[0];
                                st.dragStartPos[1] = srcArr[1];
                                st.dragStartPos[2] = srcArr[2];
                                st.dragIndices.clear();
                                st.dragStartMulti.clear();
                                st.dragIndices.push_back(st.selectedIdx);
                                for (int idx : st.multiSelected) {
                                    if (idx != st.selectedIdx && idx >= 0 && idx < (int)st.objects.size())
                                        st.dragIndices.push_back(idx);
                                }
                                for (int idx : st.dragIndices) {
                                    const auto& po = st.objects[idx].pos;
                                    st.dragStartMulti.push_back({po[0], po[1], po[2]});
                                }
                                st.snapCandidates.clear();
                                if (st.gizmo == GizmoMode::Move) {
                                    for (const auto& mv : st.loadedMeshVerts) {
                                        float sdx = mv.x - selO.pos[0], sdy = mv.y - selO.pos[1], sdz = mv.z - selO.pos[2];
                                        if (sdx * sdx + sdy * sdy + sdz * sdz <= 25.0f * 25.0f)
                                            st.snapCandidates.push_back({mv.x, mv.y, mv.z});
                                    }
                                    for (int oi = 0; oi < (int)st.objects.size(); ++oi) {
                                        if (std::find(st.dragIndices.begin(), st.dragIndices.end(), oi) != st.dragIndices.end()) continue;
                                        st.snapCandidates.push_back({st.objects[oi].pos[0], st.objects[oi].pos[1], st.objects[oi].pos[2]});
                                    }
                                }
                            } else {
                                if (st.part == PartMode::Points && !st.loadedMeshVerts.empty()) {
                                    int bestV = -1;
                                    float bestD = 18.0f;
                                    for (int vi = 0; vi < (int)st.loadedMeshVerts.size(); ++vi) {
                                        float sx, sy;
                                        const auto& mv = st.loadedMeshVerts[vi];
                                        if (!ProjectWorldToScreen(st, mv.x, mv.y, mv.z, winW, winH, sx, sy)) continue;
                                        float d = std::hypot((float)ev.button.x - sx, (float)ev.button.y - sy);
                                        if (d < bestD) { bestD = d; bestV = vi; }
                                    }
                                    st.selectedVertIdx = bestV;
                                    if (bestV >= 0) std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected vertex #%d", bestV);
                                } else if (st.part == PartMode::Faces && !st.loadedMeshTris.empty()) {
                                    int bestT = -1;
                                    float bestD = 24.0f;
                                    for (int ti = 0; ti < (int)st.loadedMeshTris.size(); ++ti) {
                                        const auto& tr = st.loadedMeshTris[ti];
                                        const auto& a = st.loadedMeshVerts[tr.i0];
                                        const auto& b = st.loadedMeshVerts[tr.i1];
                                        const auto& c = st.loadedMeshVerts[tr.i2];
                                        float cx = (a.x + b.x + c.x) / 3.0f;
                                        float cy = (a.y + b.y + c.y) / 3.0f;
                                        float cz = (a.z + b.z + c.z) / 3.0f;
                                        float sx, sy;
                                        if (!ProjectWorldToScreen(st, cx, cy, cz, winW, winH, sx, sy)) continue;
                                        float d = std::hypot((float)ev.button.x - sx, (float)ev.button.y - sy);
                                        if (d < bestD) { bestD = d; bestT = ti; }
                                    }
                                    st.selectedTriIdx = bestT;
                                    if (bestT >= 0) {
                                        SDL_Keymod fmods = SDL_GetModState();
                                        if ((fmods & (KMOD_SHIFT | KMOD_CTRL)) != 0) {
                                            auto it = std::find(st.selectedFaces.begin(), st.selectedFaces.end(), bestT);
                                            if (it != st.selectedFaces.end()) st.selectedFaces.erase(it);
                                            else st.selectedFaces.push_back(bestT);
                                            st.selectedTriIdx = bestT;
                                        } else {
                                            st.selectedFaces.clear();
                                            st.selectedFaces.push_back(bestT);
                                        }
                                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected face #%d (%zu selected)", bestT, st.selectedFaces.size());
                                    } else {
                                        st.selectedFaces.clear();
                                    }
                                } else {
                                    int hit = PickObjectAtScreen(st, (float)ev.button.x, (float)ev.button.y, winW, winH);
                                    if (hit < 0) {
                                        st.rectSelecting = true;
                                        st.rectStart[0] = (float)ev.button.x;
                                        st.rectStart[1] = (float)ev.button.y;
                                        st.rectEnd[0] = st.rectStart[0];
                                        st.rectEnd[1] = st.rectStart[1];
                                    }
                                    st.selectedIdx = hit;
                                    if (hit >= 0) {
                                        st.selectedWorldIdx = -1; st.selectedEventIdx = -1; st.selectedSpawnIdx = -1;
                                        SDL_Keymod mods = SDL_GetModState();
                                        if ((mods & (KMOD_SHIFT | KMOD_CTRL)) != 0) {
                                            auto it = std::find(st.multiSelected.begin(), st.multiSelected.end(), hit);
                                            if (it != st.multiSelected.end()) st.multiSelected.erase(it);
                                            else st.multiSelected.push_back(hit);
                                            st.selectedIdx = hit;
                                        } else {
                                            st.multiSelected.clear();
                                            st.selectedIdx = hit;
                                        }
                                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected: %s [%s]",
                                                      st.objects[hit].id.c_str(), st.objects[hit].kind.c_str());
                                    } else {
                                        // 1) Try picking map events / doors / FMVs / items
                                        int bestEv = -1; float bestEvD = 30.0f;
                                        for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
                                            const auto& mev = st.mapEvents[ei];
                                            if (!mev.hasPos) continue;
                                            bool isDoor = (mev.kind == "door");
                                            if ((isDoor && !st.showDoors) || (!isDoor && !st.showEvents)) continue;
                                            float sx, sy;
                                            if (!ProjectWorldToScreen(st, mev.x, mev.y + 0.8f, mev.z, winW, winH, sx, sy)) continue;
                                            float d = std::hypot((float)ev.button.x - sx, (float)ev.button.y - sy);
                                            if (d < bestEvD) { bestEvD = d; bestEv = ei; }
                                        }
                                        // 2) Try picking map spawn points
                                        int bestSp = -1; float bestSpD = 30.0f;
                                        if (bestEv < 0 && st.showSpawns) {
                                            for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
                                                const auto& sp = st.mapSpawns[si];
                                                float sx, sy;
                                                if (!ProjectWorldToScreen(st, sp.x, 0.7f, sp.z, winW, winH, sx, sy)) continue;
                                                float d = std::hypot((float)ev.button.x - sx, (float)ev.button.y - sy);
                                                if (d < bestSpD) { bestSpD = d; bestSp = si; }
                                            }
                                        }
                                        if (bestEv >= 0) {
                                            st.selectedEventIdx = bestEv; st.selectedSpawnIdx = -1; st.selectedWorldIdx = -1;
                                            ImGui::SetWindowFocus("Inspector");
                                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected event: %s", st.mapEvents[bestEv].label.c_str());
                                        } else if (bestSp >= 0) {
                                            st.selectedSpawnIdx = bestSp; st.selectedEventIdx = -1; st.selectedWorldIdx = -1;
                                            ImGui::SetWindowFocus("Inspector");
                                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected spawn: %s [%d:%d]",
                                                          st.mapSpawns[bestSp].chara.c_str(), st.mapSpawns[bestSp].group, st.mapSpawns[bestSp].slot);
                                        } else {
                                            // 3) Raycast / screen-pick real .IPD WorldInstances (church pews, chairs, props, signs, cars!)
                                            int bestW = -1; float bestWD = 42.0f;
                                            for (int wi = 0; wi < (int)st.worldInstances.size(); ++wi) {
                                                const auto& inst = st.worldInstances[wi];
                                                float cx = (inst.minB[0] + inst.maxB[0]) * 0.5f;
                                                float cy = (inst.minB[1] + inst.maxB[1]) * 0.5f;
                                                float cz = (inst.minB[2] + inst.maxB[2]) * 0.5f;
                                                float sx, sy;
                                                if (!ProjectWorldToScreen(st, cx, cy, cz, winW, winH, sx, sy)) continue;
                                                float d = std::hypot((float)ev.button.x - sx, (float)ev.button.y - sy);
                                                if (d < bestWD) { bestWD = d; bestW = wi; }
                                            }
                                            st.selectedWorldIdx = bestW;
                                            st.selectedEventIdx = -1; st.selectedSpawnIdx = -1;
                                            if (bestW >= 0) {
                                                ImGui::SetWindowFocus("Inspector");
                                                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected world object: %s",
                                                              st.worldInstances[bestW].name.c_str());
                                            } else {
                                                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Clicked empty space.");
                                            }
                                        }
                                    }
                                }
                            }
                        } else if (ev.type == SDL_MOUSEBUTTONUP) {
                            st.activeGizmoAxis = -1;
                            st.snapCandidates.clear();
                            st.snapMarkerValid = false;
                            if (st.rectSelecting) {
                                st.rectSelecting = false;
                                float rx0 = std::min(st.rectStart[0], st.rectEnd[0]);
                                float rx1 = std::max(st.rectStart[0], st.rectEnd[0]);
                                float ry0 = std::min(st.rectStart[1], st.rectEnd[1]);
                                float ry1 = std::max(st.rectStart[1], st.rectEnd[1]);
                                if (rx1 - rx0 > 4.0f || ry1 - ry0 > 4.0f) {
                                    bool add = (SDL_GetModState() & KMOD_SHIFT) != 0;
                                    if (!add) st.multiSelected.clear();
                                    int count = 0;
                                    for (int i = 0; i < (int)st.objects.size(); ++i) {
                                        const auto& o = st.objects[i];
                                        if (!o.visible) continue;
                                        if (st.activeRoomFilter >= 0 && o.roomIdx != st.activeRoomFilter) continue;
                                        float sx, sy;
                                        if (!ProjectWorldToScreen(st, o.pos[0], o.pos[1] + 0.5f, o.pos[2], winW, winH, sx, sy)) continue;
                                        if (sx >= rx0 && sx <= rx1 && sy >= ry0 && sy <= ry1) {
                                            if (std::find(st.multiSelected.begin(), st.multiSelected.end(), i) == st.multiSelected.end())
                                                st.multiSelected.push_back(i);
                                            st.selectedIdx = i;
                                            count++;
                                        }
                                    }
                                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected %d object(s) in rectangle", count);
                                }
                            }
                        }
                    } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                        btn = 1;
                        rightMouseDown = (ev.type == SDL_MOUSEBUTTONDOWN);
                        if (ev.type == SDL_MOUSEBUTTONDOWN && !io.WantCaptureMouse &&
                            (SDL_GetModState() & KMOD_SHIFT) != 0) {
                            float ro[3], rd[3];
                            ScreenRay(st, (float)ev.button.x, (float)ev.button.y, winW, winH, ro, rd);
                            if (std::fabs(rd[1]) > 1e-5f) {
                                float t = -ro[1] / rd[1];
                                if (t > 0.0f) {
                                    st.cursorPos[0] = ro[0] + rd[0] * t;
                                    st.cursorPos[1] = 0.0f;
                                    st.cursorPos[2] = ro[2] + rd[2] * t;
                                    st.hasCursor = true;
                                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "3D cursor at (%.2f, %.2f)", st.cursorPos[0], st.cursorPos[2]);
                                }
                            }
                        }
                    } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                        btn = 2;
                    }
                    if (btn != -1) io.AddMouseButtonEvent(btn, ev.type == SDL_MOUSEBUTTONDOWN);
                    break;
                }
                case SDL_MOUSEWHEEL:
                    io.AddMouseWheelEvent((float)ev.wheel.x, (float)ev.wheel.y);
                    break;
                case SDL_TEXTINPUT:
                    io.AddInputCharactersUTF8(ev.text.text);
                    break;
                case SDL_KEYDOWN:
                case SDL_KEYUP: {
                    bool down = (ev.type == SDL_KEYDOWN);
                    io.AddKeyEvent(ImGuiMod_Ctrl, (ev.key.keysym.mod & KMOD_CTRL) != 0);
                    io.AddKeyEvent(ImGuiMod_Shift, (ev.key.keysym.mod & KMOD_SHIFT) != 0);
                    io.AddKeyEvent(ImGuiMod_Alt, (ev.key.keysym.mod & KMOD_ALT) != 0);
                    ImGuiKey k = SDL2KeyToImGuiKey(ev.key.keysym.sym);
                    if (k != ImGuiKey_None) io.AddKeyEvent(k, down);
                    if (down && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_s) {
                        SaveModObjects(st);
                    }
                    if (down && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_z && !io.WantTextInput) {
                        DoUndo(st);
                    }
                    if (down && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_y && !io.WantTextInput) {
                        DoRedo(st);
                    }
                    if (down && !io.WantTextInput && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_c) {
                        CopySelected(st, false);
                    }
                    if (down && !io.WantTextInput && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_x) {
                        CopySelected(st, true);
                    }
                    if (down && !io.WantTextInput && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_v) {
                        PasteClipboard(st);
                    }
                    if (down && !io.WantTextInput && ev.key.keysym.sym == SDLK_F2) {
                        if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                            st.renameIdx = st.selectedIdx;
                            st.renameFocus = 1;
                            std::strncpy(st.renameBuf, st.objects[st.selectedIdx].id.c_str(), sizeof(st.renameBuf) - 1);
                            st.renameBuf[sizeof(st.renameBuf) - 1] = '\0';
                        }
                    }
                    if (down && ev.key.keysym.sym == SDLK_F1) {
                        st.showHelp = !st.showHelp;
                    }
                    if (down && !io.WantTextInput && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_a) {
                        st.multiSelected.clear();
                        for (int i = 0; i < (int)st.objects.size(); ++i) st.multiSelected.push_back(i);
                        st.selectedIdx = -1;
                    }
                    if (down && !io.WantTextInput && ev.key.keysym.sym == SDLK_ESCAPE) {
                        st.selectedIdx = -1;
                        st.multiSelected.clear();
                        st.selectedEventIdx = -1;
                        st.selectedSpawnIdx = -1;
                        st.selectedPointIdx = -1;
                        st.selectedWorldIdx = -1;
                        st.tool = ToolKind::None;
                        st.toolPoints.clear();
                    }
                    if (down && !io.WantTextInput && ev.key.keysym.sym == SDLK_m && !(ev.key.keysym.mod & KMOD_CTRL)) {
                        int axis = (ev.key.keysym.mod & KMOD_SHIFT) ? 2 : 0;
                        float pivot = (st.mirrorAboutCursor && st.hasCursor) ? st.cursorPos[axis] : 0.0f;
                        bool any = false;
                        PushUndo(st);
                        auto mirrorOne = [&](int idx) {
                            if (idx < 0 || idx >= (int)st.objects.size()) return;
                            st.objects[idx].pos[axis] = 2.0f * pivot - st.objects[idx].pos[axis];
                            st.objects[idx].rot[1] = -st.objects[idx].rot[1];
                            any = true;
                        };
                        if (st.selectedIdx >= 0) mirrorOne(st.selectedIdx);
                        for (int idx : st.multiSelected) mirrorOne(idx);
                        if (!any) st.undoStack.pop_back();
                        else st.unsaved = true;
                    }
                    if (down && !io.WantTextInput && st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                        auto& selObj = st.objects[st.selectedIdx];
                        float step = st.snapGrid ? st.snapStep : 0.1f;
                        if (ev.key.keysym.sym == SDLK_LEFT)     { PushUndo(st); selObj.pos[0] -= step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_RIGHT)    { PushUndo(st); selObj.pos[0] += step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_UP)       { PushUndo(st); selObj.pos[2] -= step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_DOWN)     { PushUndo(st); selObj.pos[2] += step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_PAGEUP)   { PushUndo(st); selObj.pos[1] += step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_PAGEDOWN) { PushUndo(st); selObj.pos[1] -= step; st.unsaved = true; }
                        if (ev.key.keysym.sym == SDLK_f) {
                            st.camPos[0] = selObj.pos[0];
                            st.camPos[1] = selObj.pos[1] + 3.0f;
                            st.camPos[2] = selObj.pos[2] + 6.0f;
                        }
                        if (ev.key.keysym.sym == SDLK_d && (ev.key.keysym.mod & KMOD_CTRL)) {
                            PushUndo(st);
                            EditorObject copy = selObj;
                            copy.id += "_copy";
                            copy.pos[0] += 1.0f;
                            st.objects.push_back(copy);
                            st.selectedIdx = (int)st.objects.size() - 1;
                            st.unsaved = true;
                        }
                        if (ev.key.keysym.sym == SDLK_DELETE) {
                            PushUndo(st);
                            st.objects.erase(st.objects.begin() + st.selectedIdx);
                            st.selectedIdx = -1;
                            st.unsaved = true;
                        }
                    }
                    break;
                }
            }
        }

        if (rightMouseDown) {
            const Uint8* keys = SDL_GetKeyboardState(nullptr);
            float fwdX = -std::sin(st.camYaw) * std::cos(st.camPitch);
            float fwdY = std::sin(st.camPitch);
            float fwdZ = -std::cos(st.camYaw) * std::cos(st.camPitch);
            float rightX = std::cos(st.camYaw);
            float rightZ = -std::sin(st.camYaw);
            float spd = st.camSpeed * dt * (keys[SDL_SCANCODE_LSHIFT] ? 2.5f : 1.0f);

            if (keys[SDL_SCANCODE_W]) { st.camPos[0] += fwdX * spd; st.camPos[1] += fwdY * spd; st.camPos[2] += fwdZ * spd; }
            if (keys[SDL_SCANCODE_S]) { st.camPos[0] -= fwdX * spd; st.camPos[1] -= fwdY * spd; st.camPos[2] -= fwdZ * spd; }
            if (keys[SDL_SCANCODE_D]) { st.camPos[0] += rightX * spd; st.camPos[2] += rightZ * spd; }
            if (keys[SDL_SCANCODE_A]) { st.camPos[0] -= rightX * spd; st.camPos[2] -= rightZ * spd; }
            if (keys[SDL_SCANCODE_E]) { st.camPos[1] += spd; }
            if (keys[SDL_SCANCODE_Q]) { st.camPos[1] -= spd; }
        }

        io.DisplaySize = ImVec2((float)winW, (float)winH);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

        ImGui::NewFrame();

        ImGuiViewport* vp = ImGui::GetMainViewport();
        ImVec2 dockPos(62.0f, 54.0f);
        ImVec2 dockSize(std::max(100.0f, vp->Size.x - 62.0f), std::max(100.0f, vp->Size.y - 80.0f));
        ImGui::SetNextWindowPos(dockPos);
        ImGui::SetNextWindowSize(dockSize);
        ImGui::SetNextWindowViewport(vp->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##DockHost", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoDocking);
        ImGui::PopStyleVar(3);
        ImGuiID dockspace_id = ImGui::GetID("MainDockSpace");
        ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);
        ImGui::End();

        if (st.resetLayout) {
            st.resetLayout = false;
            ImGui::DockBuilderRemoveNode(dockspace_id);
            ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockspace_id, dockSize);

            ImGuiID dock_main = dockspace_id;
            ImGuiID dock_left = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Left, 0.20f, nullptr, &dock_main);
            ImGuiID dock_right = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Right, 0.24f, nullptr, &dock_main);
            ImGuiID dock_bottom = ImGui::DockBuilderSplitNode(dock_main, ImGuiDir_Down, 0.26f, nullptr, &dock_main);
            ImGui::DockBuilderDockWindow("Model viewer", dock_bottom);

            ImGui::DockBuilderDockWindow("Scene", dock_left);
            ImGui::DockBuilderDockWindow("Models", dock_left);
            ImGui::DockBuilderDockWindow("Grid & point", dock_left);
            ImGui::DockBuilderDockWindow("Mod", dock_left);
            ImGui::DockBuilderDockWindow("Inspector", dock_right);
            ImGui::DockBuilderDockWindow("Mesh", dock_right);
            ImGui::DockBuilderDockWindow("UV Editor", dock_right);
            ImGui::DockBuilderDockWindow("Textures", dock_right);
            ImGui::DockBuilderDockWindow("Collision", dock_right);
            ImGui::DockBuilderDockWindow("Weather", dock_right);
            ImGui::DockBuilderDockWindow("Layers", dock_right);
            ImGui::DockBuilderDockWindow("Cameras", dock_right);
            ImGui::DockBuilderDockWindow("Lua Editor", dock_right);
            ImGui::DockBuilderDockWindow("Console", dock_right);
            ImGui::DockBuilderFinish(dockspace_id);
        }

        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("Editor")) {
                if (ImGui::MenuItem("Save", "Ctrl+S")) SaveModObjects(st);
                if (ImGui::MenuItem("Exit")) running = false;
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Edit")) {
                if (ImGui::MenuItem("Undo", "Ctrl+Z")) DoUndo(st);
                if (ImGui::MenuItem("Redo", "Ctrl+Y")) DoRedo(st);
                ImGui::Separator();
                bool hasSel = (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size());
                bool hasAnySel = hasSel || !st.multiSelected.empty();
                if (ImGui::MenuItem("Cut", "Ctrl+X", false, hasAnySel)) CopySelected(st, true);
                if (ImGui::MenuItem("Copy", "Ctrl+C", false, hasAnySel)) CopySelected(st, false);
                if (ImGui::MenuItem("Paste", "Ctrl+V", false, !st.clipboard.empty())) PasteClipboard(st);
                if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, hasSel)) {
                    PushUndo(st);
                    EditorObject copy = st.objects[st.selectedIdx];
                    copy.id += "_copy";
                    copy.pos[0] += 1.0f;
                    st.objects.push_back(copy);
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Delete", "Del", false, hasSel)) {
                    PushUndo(st);
                    st.objects.erase(st.objects.begin() + st.selectedIdx);
                    st.selectedIdx = -1;
                    st.multiSelected.clear();
                    st.unsaved = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Select all", "Ctrl+A")) {
                    st.multiSelected.clear();
                    for (int i = 0; i < (int)st.objects.size(); ++i) st.multiSelected.push_back(i);
                    st.selectedIdx = -1;
                }
                if (ImGui::MenuItem("Select none", "Esc")) {
                    st.selectedIdx = -1;
                    st.multiSelected.clear();
                    st.selectedEventIdx = -1;
                    st.selectedSpawnIdx = -1;
                    st.selectedPointIdx = -1;
                    st.selectedWorldIdx = -1;
                }
                ImGui::Separator();
                ImGui::MenuItem("Mirror about 3D cursor", nullptr, &st.mirrorAboutCursor);
                bool aboutCursor = st.mirrorAboutCursor && st.hasCursor;
                if (ImGui::MenuItem("Mirror X", "M", false, hasAnySel)) {
                    PushUndo(st);
                    float pivot = aboutCursor ? st.cursorPos[0] : 0.0f;
                    auto mirrorOne = [&](int idx) {
                        if (idx < 0 || idx >= (int)st.objects.size()) return;
                        st.objects[idx].pos[0] = 2.0f * pivot - st.objects[idx].pos[0];
                        st.objects[idx].rot[1] = -st.objects[idx].rot[1];
                    };
                    if (hasSel) mirrorOne(st.selectedIdx);
                    for (int idx : st.multiSelected) mirrorOne(idx);
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Mirror Z", "Shift+M", false, hasAnySel)) {
                    PushUndo(st);
                    float pivot = aboutCursor ? st.cursorPos[2] : 0.0f;
                    auto mirrorOne = [&](int idx) {
                        if (idx < 0 || idx >= (int)st.objects.size()) return;
                        st.objects[idx].pos[2] = 2.0f * pivot - st.objects[idx].pos[2];
                        st.objects[idx].rot[1] = -st.objects[idx].rot[1];
                    };
                    if (hasSel) mirrorOne(st.selectedIdx);
                    for (int idx : st.multiSelected) mirrorOne(idx);
                    st.unsaved = true;
                }
                if (ImGui::BeginMenu("Align", hasAnySel)) {
                    static const char* axisNames[3] = { "X", "Y", "Z" };
                    static const char* modeNames[3] = { "low", "center", "high" };
                    for (int ax = 0; ax < 3; ++ax) {
                        if (ImGui::BeginMenu(axisNames[ax])) {
                            for (int md = 0; md < 3; ++md) {
                                std::string lbl = std::string(modeNames[md]);
                                if (ImGui::MenuItem(lbl.c_str())) AlignSelected(st, ax, md);
                            }
                            ImGui::EndMenu();
                        }
                    }
                    ImGui::EndMenu();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Drop to floor", "End", false, hasAnySel)) DropSelectedToFloor(st);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Create")) {
                if (ImGui::MenuItem("Model")) {
                    st.objects.push_back({"model_" + std::to_string(st.objects.size() + 1), "model", {0, 0, 0}, {0, 0, 0}, {1, 1, 1}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Collision Floor")) {
                    st.objects.push_back({"floor_" + std::to_string(st.objects.size() + 1), "floor", {0, 0, 0}, {0, 0, 0}, {2, 0.2f, 2}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Collision Wall")) {
                    st.objects.push_back({"wall_" + std::to_string(st.objects.size() + 1), "wall", {0, 0, 0}, {0, 0, 0}, {2, 2.0f, 0.2f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Camera Zone")) {
                    st.objects.push_back({"cam_" + std::to_string(st.objects.size() + 1), "camera", {st.camPos[0], st.camPos[1] - 2.0f, st.camPos[2]}, {0, 0, 0}, {1, 1, 1}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Event / Trigger")) {
                    st.objects.push_back({"event_" + std::to_string(st.objects.size() + 1), "event", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {1, 1, 1}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Spawn (Chara)")) {
                    st.objects.push_back({"spawn_" + std::to_string(st.objects.size() + 1), "spawn", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {0.8f, 1.8f, 0.8f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Pickup (Item)")) {
                    st.objects.push_back({"pickup_" + std::to_string(st.objects.size() + 1), "pickup", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {1.0f, 1.0f, 1.0f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Door")) {
                    st.objects.push_back({"door_" + std::to_string(st.objects.size() + 1), "door", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {1.0f, 2.2f, 0.2f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Room")) {
                    st.objects.push_back({"room_" + std::to_string(st.objects.size() + 1), "room", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {10.0f, 4.0f, 10.0f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                if (ImGui::MenuItem("Weather Zone")) {
                    st.objects.push_back({"weather_" + std::to_string(st.objects.size() + 1), "weather", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {8.0f, 4.0f, 8.0f}});
                    st.selectedIdx = (int)st.objects.size() - 1;
                    st.unsaved = true;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View")) {
                ImGui::MenuItem("Grid", nullptr, &st.showGrid);
                ImGui::MenuItem("Ground / Asphalt", nullptr, &st.showGround);
                ImGui::MenuItem("Wireframe", nullptr, &st.showWireframe);
                ImGui::MenuItem("Models", nullptr, &st.showModels);
                ImGui::MenuItem("Collision", nullptr, &st.showCollision);
                ImGui::MenuItem("Cameras", nullptr, &st.showCameras);
                ImGui::MenuItem("Billboards / Foliage", nullptr, &st.showBillboards);
                ImGui::MenuItem("Rooms", nullptr, &st.showRooms);
                ImGui::MenuItem("World objects", nullptr, &st.showWorldObjects);
                ImGui::MenuItem("Spawns", nullptr, &st.showSpawns);
                ImGui::MenuItem("Doors", nullptr, &st.showDoors);
                ImGui::MenuItem("Events", nullptr, &st.showEvents);
                ImGui::MenuItem("Map points", nullptr, &st.showMapPoints);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Maps")) {
                const char* groups[] = { "map0", "map1", "map2", "map3", "map4", "map5", "map6", "map7" };
                for (const char* grp : groups) {
                    if (ImGui::BeginMenu(grp)) {
                        for (const auto& me : kMapEntries) {
                            if (std::strcmp(me.group, grp) != 0) continue;
                            bool active = (st.currentMap == me.id);
                            std::string lbl = std::string(me.id) + "  " + me.title;
                            if (ImGui::MenuItem(lbl.c_str(), nullptr, active)) {
                                if (!active) {
                                    if (st.unsaved) {
                                        st.pendingSwitchKind = 1;
                                        st.pendingSwitchId = me.id;
                                    } else {
                                        st.currentMap = me.id;
                                        st.pendingLoadMap = me.id;
                                        st.pendingLoadFrames = 2;
                                    }
                                }
                            }
                        }
                        ImGui::EndMenu();
                    }
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Help")) {
                if (ImGui::MenuItem("Controls & Shortcuts", "F1")) st.showHelp = true;
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Layout")) {
                if (ImGui::MenuItem("Reset layout")) st.resetLayout = true;
                if (ImGui::MenuItem("Save layout")) {
                    ImGui::SaveIniSettingsToDisk("editor_layout.ini");
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Saved layout to editor_layout.ini");
                }
                if (ImGui::MenuItem("Load layout")) {
                    ImGui::LoadIniSettingsFromDisk("editor_layout.ini");
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Loaded layout from editor_layout.ini");
                }
                ImGui::EndMenu();
            }
            ImGui::SameLine();
            if (ImGui::MenuItem("Load Full Map")) {
                LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
            }
            ImGui::Separator();
            ImGui::Text("Map: %s", st.currentMap.c_str());
            ImGui::Separator();
            int roomMax = (int)st.detectedRooms.size() - 1;
            auto jumpToRoom = [&](int r) {
                st.activeRoomFilter = r;
                if (r >= 0 && r < (int)st.detectedRooms.size()) {
                    const auto& dr = st.detectedRooms[r];
                    st.camPos[0] = dr.cx;
                    st.camPos[1] = dr.cy + 10.0f;
                    st.camPos[2] = dr.cz + 14.0f;
                    st.camPitch = -0.50f;
                    st.camYaw = 0.0f;
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Room %d/%d: %s (%d objs)",
                                  r + 1, roomMax + 1, dr.name.c_str(), dr.objCount);
                }
            };
            if (ImGui::SmallButton("<")) { if (roomMax >= 0) jumpToRoom(std::max(-1, st.activeRoomFilter - 1)); }
            ImGui::SameLine();
            std::string roomBtnLabel = (st.activeRoomFilter >= 0 && st.activeRoomFilter < (int)st.detectedRooms.size())
                ? (st.detectedRooms[st.activeRoomFilter].name + " (" + std::to_string(st.activeRoomFilter + 1) + "/" + std::to_string(st.detectedRooms.size()) + ")")
                : ("Rooms (" + std::to_string(st.detectedRooms.size()) + ")");
            if (ImGui::BeginMenu(roomBtnLabel.c_str())) {
                if (ImGui::MenuItem("All rooms", nullptr, st.activeRoomFilter == -1)) { st.activeRoomFilter = -1; }
                ImGui::Separator();
                for (int ri = 0; ri < (int)st.detectedRooms.size(); ++ri) {
                    const auto& dr = st.detectedRooms[ri];
                    std::string itemLbl = dr.name + "  (" + std::to_string(dr.objCount) + " objs)";
                    if (ImGui::MenuItem(itemLbl.c_str(), nullptr, st.activeRoomFilter == ri)) {
                        jumpToRoom(ri);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(">")) { if (roomMax >= 0) jumpToRoom(std::min(roomMax, st.activeRoomFilter + 1)); }
            ImGui::Separator();
            ImGui::TextColored(st.unsaved ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f) : ImVec4(0.6f, 0.85f, 0.6f, 1.0f),
                               "Mod: %s%s", st.currentMod.c_str(), st.unsaved ? " *" : "");
            ImGui::EndMainMenuBar();
        }

        // Top Toolbar (Keklick-style)
        ImGui::SetNextWindowPos(ImVec2(0, 20));
        ImGui::SetNextWindowSize(ImVec2((float)winW, 34));
        ImGui::Begin("##TopToolbar", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoDocking);
        if (ImGui::Button("Save")) SaveModObjects(st);
        ImGui::SameLine();
        if (ImGui::Button("Undo")) DoUndo(st);
        ImGui::SameLine();
        if (ImGui::Button("Redo")) DoRedo(st);
        ImGui::SameLine(); ImGui::Text("|"); ImGui::SameLine();
        auto gizBtn = [&](const char* label, GizmoMode mode) {
            bool act = (st.gizmo == mode);
            if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.15f, 1.0f));
            if (ImGui::Button(label)) st.gizmo = mode;
            if (act) ImGui::PopStyleColor();
            ImGui::SameLine();
        };
        gizBtn("Select", GizmoMode::Select);
        gizBtn("Move", GizmoMode::Move);
        gizBtn("Rotate", GizmoMode::Rotate);
        gizBtn("Scale", GizmoMode::Scale);
        ImGui::Text("|"); ImGui::SameLine();
        auto partBtn = [&](const char* label, PartMode pm) {
            bool act = (st.part == pm);
            if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.55f, 0.85f, 1.0f));
            if (ImGui::Button(label)) st.part = pm;
            if (act) ImGui::PopStyleColor();
            ImGui::SameLine();
        };
        partBtn("Obj", PartMode::Object);
        partBtn("Pts", PartMode::Points);
        partBtn("Edg", PartMode::Edges);
        partBtn("Fac", PartMode::Faces);
        ImGui::Text("|"); ImGui::SameLine();
        ImGui::Checkbox("Snap", &st.snapGrid);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60);
        ImGui::DragFloat("##Step", &st.snapStep, 0.05f, 0.05f, 4.0f, "%.2f");
        ImGui::SameLine();
        ImGui::Checkbox("Snap geo", &st.snapGeo);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Snap moves to map mesh vertices and other objects' corners");
        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        ImGui::Checkbox("Wire", &st.showWireframe);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show wireframe overlay on map geometry");
        ImGui::SameLine();
        ImGui::Checkbox("Col", &st.showCollision);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show walkable & wall collision overlay");
        ImGui::SameLine();
        ImGui::Checkbox("Cam", &st.showCameras);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show camera trigger zones");
        ImGui::SameLine();
        ImGui::Checkbox("BB", &st.showBillboards);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show billboard sprites & markers");
        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        if (ImGui::Button("Load Map")) LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load all rooms/geometry for the current map");
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.44f, 0.72f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.54f, 0.86f, 1.0f));
        if (ImGui::Button("Test Here")) {
            SaveModObjects(st);
            char* basePath = SDL_GetBasePath();
            std::string exePath = basePath ? (std::string(basePath) + "SilentHillPC.exe") : "SilentHillPC.exe";
            if (basePath) SDL_free(basePath);
            float sx = st.camPos[0], sy = 0.0f, sz = st.camPos[2];
            if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
                sx = st.objects[st.selectedIdx].pos[0];
                sy = st.objects[st.selectedIdx].pos[1];
                sz = st.objects[st.selectedIdx].pos[2];
            }
            char cmd[768];
            std::snprintf(cmd, sizeof(cmd),
                          "start \"\" \"%s\" --mod %s --map %s --spawn %.2f %.2f %.2f --mapeditor-overlay",
                          exePath.c_str(), st.currentMod.c_str(), st.currentMap.c_str(), sx, sy, sz);
            std::system(cmd);
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Testing %s at (%.1f, %.1f, %.1f) (F8 overlay in-process).",
                          st.currentMap.c_str(), sx, sy, sz);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save & spawn in-game right at the camera or selected object");
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.54f, 0.34f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.42f, 1.0f));
        if (ImGui::Button("Play Mod")) {
            SaveModObjects(st);
            char* basePath = SDL_GetBasePath();
            std::string exePath = basePath ? (std::string(basePath) + "SilentHillPC.exe") : "SilentHillPC.exe";
            if (basePath) SDL_free(basePath);
            char cmd[768];
            std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s", exePath.c_str(), st.currentMod.c_str());
            std::system(cmd);
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save & launch SilentHillPC.exe from the title menu with this mod");
#ifdef _WIN32
        ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
        if (g_mcpListen != INVALID_SOCKET) {
            ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.50f, 1.0f), "MCP: ON");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("MCP server listening on http://127.0.0.1:8765/mcp");
        } else {
            ImGui::TextDisabled("MCP: OFF");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Start MCP from the Console tab to connect an agent");
        }
#endif
        ImGui::End();

        // Left Vertical Tool Strip
        ImGui::SetNextWindowPos(ImVec2(0, 54));
        ImGui::SetNextWindowSize(ImVec2(62, (float)winH - 80));
        ImGui::Begin("##ToolStrip", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoDocking);
        auto addToolObj = [&](const char* idStr, const char* tip, const char* kind, int iconType, float sx, float sy, float sz) {
            ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::Button(idStr, ImVec2(46, 30))) {
                PushUndo(st);
                EditorObject eo;
                eo.id = std::string(kind) + "_" + std::to_string(st.objects.size() + 1);
                eo.kind = kind;
                eo.pos[0] = st.camPos[0]; eo.pos[1] = 0.0f; eo.pos[2] = st.camPos[2];
                eo.scale[0] = sx; eo.scale[1] = sy; eo.scale[2] = sz;
                eo.roomIdx = (st.activeRoomFilter >= 0) ? st.activeRoomFilter : 0;
                st.objects.push_back(eo);
                st.selectedIdx = (int)st.objects.size() - 1;
                st.multiSelected.clear();
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created %s at camera.", kind);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 c(pos.x + 23.0f, pos.y + 15.0f);
            ImU32 col = IM_COL32(225, 232, 245, 255);
            if (iconType == 0) { // cube (model)
                dl->AddRect(ImVec2(c.x-7, c.y-7), ImVec2(c.x+7, c.y+7), col, 0, 0, 1.5f);
                dl->AddLine(ImVec2(c.x-7, c.y-7), ImVec2(c.x, c.y-11), col, 1.2f);
                dl->AddLine(ImVec2(c.x+7, c.y-7), ImVec2(c.x+10, c.y-11), col, 1.2f);
            } else if (iconType == 1) { // floor slab
                dl->AddQuadFilled(ImVec2(c.x-9, c.y+2), ImVec2(c.x+1, c.y-4), ImVec2(c.x+9, c.y+2), ImVec2(c.x-1, c.y+8), IM_COL32(70, 210, 100, 220));
            } else if (iconType == 2) { // wall
                dl->AddRectFilled(ImVec2(c.x-8, c.y-8), ImVec2(c.x+8, c.y+8), IM_COL32(240, 145, 45, 220));
            } else if (iconType == 3) { // camera
                dl->AddRect(ImVec2(c.x-9, c.y-5), ImVec2(c.x+4, c.y+5), IM_COL32(95, 175, 255, 255), 2.0f, 0, 1.5f);
                dl->AddTriangle(ImVec2(c.x+4, c.y), ImVec2(c.x+10, c.y-5), ImVec2(c.x+10, c.y+5), IM_COL32(95, 175, 255, 255), 1.4f);
            } else if (iconType == 4) { // event bolt
                dl->AddLine(ImVec2(c.x+2, c.y-8), ImVec2(c.x-4, c.y+1), IM_COL32(255, 215, 65, 255), 2.0f);
                dl->AddLine(ImVec2(c.x-4, c.y+1), ImVec2(c.x+2, c.y+1), IM_COL32(255, 215, 65, 255), 2.0f);
                dl->AddLine(ImVec2(c.x+2, c.y+1), ImVec2(c.x-3, c.y+9), IM_COL32(255, 215, 65, 255), 2.0f);
            } else if (iconType == 5) { // spawn (person)
                dl->AddCircle(ImVec2(c.x, c.y-5), 3.5f, col, 12, 1.4f);
                dl->AddLine(ImVec2(c.x, c.y-1), ImVec2(c.x, c.y+6), col, 1.5f);
                dl->AddLine(ImVec2(c.x-5, c.y+2), ImVec2(c.x+5, c.y+2), col, 1.4f);
            } else if (iconType == 6) { // pickup diamond
                dl->AddQuad(ImVec2(c.x, c.y-8), ImVec2(c.x+7, c.y), ImVec2(c.x, c.y+8), ImVec2(c.x-7, c.y), IM_COL32(215, 120, 255, 255), 1.6f);
            } else if (iconType == 7) { // door
                dl->AddRect(ImVec2(c.x-6, c.y-9), ImVec2(c.x+6, c.y+9), IM_COL32(255, 155, 50, 255), 0, 0, 1.6f);
                dl->AddCircleFilled(ImVec2(c.x+3, c.y+1), 1.8f, IM_COL32(255, 215, 90, 255));
            } else if (iconType == 8) { // room
                dl->AddRect(ImVec2(c.x-9, c.y-7), ImVec2(c.x+9, c.y+7), col, 1.0f, 0, 1.4f);
                dl->AddLine(ImVec2(c.x, c.y-7), ImVec2(c.x, c.y+7), col, 1.2f);
            } else { // weather cloud
                dl->AddCircle(ImVec2(c.x-3, c.y-1), 4.0f, IM_COL32(140, 200, 255, 255), 12, 1.4f);
                dl->AddCircle(ImVec2(c.x+3, c.y-2), 4.5f, IM_COL32(140, 200, 255, 255), 12, 1.4f);
                dl->AddLine(ImVec2(c.x-4, c.y+5), ImVec2(c.x-6, c.y+9), IM_COL32(140, 200, 255, 255), 1.2f);
                dl->AddLine(ImVec2(c.x+2, c.y+5), ImVec2(c.x, c.y+9), IM_COL32(140, 200, 255, 255), 1.2f);
            }
        };
        addToolObj("##tMdl", "Place Model", "model", 0, 1, 1, 1);
        addToolObj("##tFlr", "Place Floor", "floor", 1, 4, 0.2f, 4);
        addToolObj("##tWal", "Place Wall", "wall", 2, 4, 2, 0.2f);
        addToolObj("##tCam", "Place Camera", "camera", 3, 1, 1, 1);
        addToolObj("##tEvt", "Place Event Trigger", "event", 4, 1, 1, 1);
        addToolObj("##tSpw", "Place Spawn / Character", "spawn", 5, 0.8f, 1.8f, 0.8f);
        addToolObj("##tPkp", "Place Pickup Item", "pickup", 6, 1, 1, 1);
        addToolObj("##tDor", "Place Door / Transition", "door", 7, 1, 2.2f, 0.2f);
        addToolObj("##tRm",  "Place Room Volume", "room", 8, 10, 4, 10);
        addToolObj("##tWth", "Place Weather Zone", "weather", 9, 8, 4, 8);
        ImGui::End();

        // Scene Outliner (hierarchical + filter + eye/lock)
        ImGui::Begin("Scene");
        ImGui::InputTextWithHint("##SceneFilter", "Filter...", st.sceneFilter, sizeof(st.sceneFilter));
        if (ImGui::Button("Undo")) DoUndo(st);
        ImGui::SameLine();
        if (ImGui::Button("Redo")) DoRedo(st);
        ImGui::Checkbox("Group", &st.sceneGroupByKind);
        ImGui::SameLine();
        ImGui::Checkbox("Nearest", &st.sceneNearest);
        ImGui::Separator();
        {
            int doorCnt = 0, evtCnt = 0, spwCnt = 0;
            for (const auto& o : st.objects) {
                if (o.kind == "door") doorCnt++;
                else if (o.kind == "event" || o.kind == "pickup") evtCnt++;
                else if (o.kind == "spawn") spwCnt++;
            }
            int mapDoorCnt = 0, mapEvtCnt = 0;
            for (const auto& ev : st.mapEvents) { if (ev.kind == "door") mapDoorCnt++; else mapEvtCnt++; }
            ImGui::Checkbox("##visDor", &st.showDoors); ImGui::SameLine();
            if (ImGui::TreeNode(("Doors and warps (" + std::to_string(doorCnt + mapDoorCnt) + ")").c_str())) {
                for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
                    const auto& ev = st.mapEvents[ei];
                    if (ev.kind != "door") continue;
                    if (ImGui::Selectable((ev.label + "##md" + std::to_string(ei)).c_str(), st.selectedEventIdx == ei)) {
                        st.selectedEventIdx = ei; st.selectedIdx = -1; st.selectedWorldIdx = -1; st.selectedSpawnIdx = -1;
                        if (ev.hasPos) { st.camPos[0] = ev.x; st.camPos[1] = 5.0f; st.camPos[2] = ev.z + 7.0f; st.camPitch = -0.45f; st.camYaw = 0.0f; }
                    }
                }
                for (int i = 0; i < (int)st.objects.size(); ++i) {
                    if (st.objects[i].kind != "door") continue;
                    std::string lbl = "#" + std::to_string(i) + " -> " + (st.objects[i].targetMap.empty() ? "(unset)" : st.objects[i].targetMap) + " pt " + std::to_string(st.objects[i].targetPoint);
                    if (ImGui::Selectable(lbl.c_str(), st.selectedIdx == i)) { st.selectedIdx = i; st.selectedWorldIdx = -1; st.selectedEventIdx = -1; }
                }
                ImGui::TreePop();
            }
            ImGui::Checkbox("##visEvt", &st.showEvents); ImGui::SameLine();
            if (ImGui::TreeNode(("Event triggers (" + std::to_string(evtCnt + mapEvtCnt) + ")").c_str())) {
                for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
                    const auto& ev = st.mapEvents[ei];
                    if (ev.kind == "door") continue;
                    if (ImGui::Selectable((ev.label + "##me" + std::to_string(ei)).c_str(), st.selectedEventIdx == ei)) {
                        st.selectedEventIdx = ei; st.selectedIdx = -1; st.selectedWorldIdx = -1; st.selectedSpawnIdx = -1;
                        if (ev.hasPos) { st.camPos[0] = ev.x; st.camPos[1] = 5.0f; st.camPos[2] = ev.z + 7.0f; st.camPitch = -0.45f; st.camYaw = 0.0f; }
                    }
                }
                for (int i = 0; i < (int)st.objects.size(); ++i) {
                    if (st.objects[i].kind != "event" && st.objects[i].kind != "pickup") continue;
                    if (ImGui::Selectable((st.objects[i].id + " [" + st.objects[i].kind + "]").c_str(), st.selectedIdx == i)) { st.selectedIdx = i; st.selectedWorldIdx = -1; st.selectedEventIdx = -1; }
                }
                ImGui::TreePop();
            }
            ImGui::Checkbox("##visSpw", &st.showSpawns); ImGui::SameLine();
            if (ImGui::TreeNode(("Spawn points (" + std::to_string(spwCnt + (int)st.mapSpawns.size()) + ")").c_str())) {
                for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
                    const auto& sp = st.mapSpawns[si];
                    std::string lbl = sp.chara + " [" + std::to_string(sp.group) + ":" + std::to_string(sp.slot) + "] " + sp.difficulty;
                    if (st.sceneFilter[0] && lbl.find(st.sceneFilter) == std::string::npos) continue;
                    if (ImGui::Selectable((lbl + "##sp" + std::to_string(si)).c_str(), st.selectedSpawnIdx == si)) {
                        st.selectedSpawnIdx = si; st.selectedIdx = -1; st.selectedWorldIdx = -1; st.selectedPointIdx = -1;
                        st.camPos[0] = sp.x; st.camPos[1] = 6.0f; st.camPos[2] = sp.z + 8.0f;
                        st.camPitch = -0.45f; st.camYaw = 0.0f;
                    }
                }
                for (int i = 0; i < (int)st.objects.size(); ++i) {
                    if (st.objects[i].kind != "spawn") continue;
                    std::string lbl = (st.objects[i].chara.empty() ? st.objects[i].id : st.objects[i].chara) + " [" + std::to_string(i) + "]";
                    if (ImGui::Selectable(lbl.c_str(), st.selectedIdx == i)) { st.selectedIdx = i; st.selectedWorldIdx = -1; st.selectedSpawnIdx = -1; }
                }
                ImGui::TreePop();
            }
            ImGui::Checkbox("##visPts", &st.showMapPoints); ImGui::SameLine();
            if (ImGui::TreeNode(("Map points, arrivals (" + std::to_string(st.mapPoints.size()) + ")").c_str())) {
                for (int pi = 0; pi < (int)st.mapPoints.size(); ++pi) {
                    const auto& mp = st.mapPoints[pi];
                    std::string lbl = "point " + std::to_string(mp.idx) + " (" + std::to_string((int)mp.x) + ", " + std::to_string((int)mp.z) + ")";
                    if (ImGui::Selectable((lbl + "##mp" + std::to_string(pi)).c_str(), st.selectedPointIdx == pi)) {
                        st.selectedPointIdx = pi; st.selectedIdx = -1; st.selectedWorldIdx = -1; st.selectedSpawnIdx = -1;
                        st.camPos[0] = mp.x; st.camPos[1] = 6.0f; st.camPos[2] = mp.z + 8.0f;
                        st.camPitch = -0.45f; st.camYaw = 0.0f;
                    }
                }
                ImGui::TreePop();
            }
            ImGui::Checkbox("##visCam", &st.showCameras); ImGui::SameLine();
            if (ImGui::TreeNode(("Cameras of the map (" + std::to_string(st.camZones.size()) + ")").c_str())) {
                ImGui::TextColored(ImVec4(0.35f, 0.65f, 1.0f, 1.0f), "Zones: %zu", st.camZones.size());
                ImGui::TreePop();
            }
            ImGui::Checkbox("##visWrld", &st.showWorldObjects); ImGui::SameLine();
            if (ImGui::TreeNode(("World objects (" + std::to_string(st.worldInstances.size()) + ")").c_str())) {
                for (int wi = 0; wi < (int)st.worldInstances.size(); ++wi) {
                    const auto& inst = st.worldInstances[wi];
                    if (st.sceneFilter[0] && inst.name.find(st.sceneFilter) == std::string::npos) continue;
                    if (ImGui::Selectable((inst.name + "##w" + std::to_string(wi)).c_str(), st.selectedWorldIdx == wi)) {
                        st.selectedWorldIdx = wi;
                        st.selectedIdx = -1;
                        st.camPos[0] = inst.pos[0];
                        st.camPos[1] = inst.pos[1] + 5.0f;
                        st.camPos[2] = inst.pos[2] + 8.0f;
                        st.camPitch = -0.45f;
                        st.camYaw = 0.0f;
                    }
                }
                ImGui::TreePop();
            }
        }
        ImGui::Separator();
        if (ImGui::TreeNodeEx("Mod Objects", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto distToCam = [&](int idx) {
                const auto& p = st.objects[idx].pos;
                float dx = p[0] - st.camPos[0], dy = p[1] - st.camPos[1], dz = p[2] - st.camPos[2];
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            std::vector<int> order;
            for (int i = 0; i < (int)st.objects.size(); ++i) {
                auto& obj = st.objects[i];
                if (st.activeRoomFilter >= 0 && obj.roomIdx != st.activeRoomFilter) continue;
                if (st.sceneFilter[0] && obj.id.find(st.sceneFilter) == std::string::npos &&
                    obj.kind.find(st.sceneFilter) == std::string::npos) continue;
                order.push_back(i);
            }
            if (st.sceneNearest) {
                std::sort(order.begin(), order.end(), [&](int a, int b) { return distToCam(a) < distToCam(b); });
            }
            bool anyDeleted = false;
            auto drawRow = [&](int i) {
                auto& obj = st.objects[i];
                ImGui::PushID(i);
                bool sel = (st.selectedIdx == i) || (std::find(st.multiSelected.begin(), st.multiSelected.end(), i) != st.multiSelected.end());
                if (ImGui::SmallButton(obj.visible ? "O" : "-")) obj.visible = !obj.visible;
                ImGui::SameLine();
                if (ImGui::SmallButton(obj.locked ? "L" : ".")) obj.locked = !obj.locked;
                ImGui::SameLine();
                {
                    ImU32 kcol = IM_COL32(220, 225, 235, 255);
                    if (obj.kind == "model") kcol = IM_COL32(140, 200, 255, 255);
                    else if (obj.kind == "mesh") kcol = IM_COL32(120, 230, 210, 255);
                    else if (obj.kind == "floor") kcol = IM_COL32(80, 220, 120, 255);
                    else if (obj.kind == "wall") kcol = IM_COL32(255, 140, 60, 255);
                    else if (obj.kind == "camera") kcol = IM_COL32(100, 170, 255, 255);
                    else if (obj.kind == "room") kcol = IM_COL32(190, 120, 255, 255);
                    else if (obj.kind == "weather") kcol = IM_COL32(130, 210, 255, 255);
                    else if (obj.kind == "event") kcol = IM_COL32(255, 215, 80, 255);
                    else if (obj.kind == "spawn") kcol = IM_COL32(255, 130, 200, 255);
                    else if (obj.kind == "pickup") kcol = IM_COL32(215, 120, 255, 255);
                    else if (obj.kind == "door") kcol = IM_COL32(255, 160, 60, 255);
                    else if (obj.kind == "hidden") kcol = IM_COL32(130, 130, 140, 255);
                    ImVec2 kp = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(kp.x + 2, kp.y + 4), ImVec2(kp.x + 10, kp.y + 12), kcol, 2.0f);
                    ImGui::Dummy(ImVec2(14, 0));
                    ImGui::SameLine();
                }
                std::string label = (obj.kind == "door" && !obj.targetMap.empty())
                    ? ("#" + std::to_string(i) + " -> " + obj.targetMap + " pt " + std::to_string(obj.targetPoint))
                    : ("#" + std::to_string(i) + " " + obj.id + " [" + obj.kind + "]");
                if (st.sceneNearest) {
                    char dbuf[32];
                    std::snprintf(dbuf, sizeof(dbuf), "  (%.1f m)", distToCam(i));
                    label += dbuf;
                }
                bool deleted = false;
                if (st.renameIdx == i) {
                    if (st.renameFocus) { ImGui::SetKeyboardFocusHere(); st.renameFocus = 0; }
                    bool commit = ImGui::InputText("##rename", st.renameBuf, sizeof(st.renameBuf), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                    if (commit || ImGui::IsItemDeactivated()) {
                        if (st.renameBuf[0] != '\0') obj.id = st.renameBuf;
                        st.renameIdx = -1;
                        st.unsaved = true;
                    }
                } else {
                    if (ImGui::Selectable(label.c_str(), sel)) {
                        ImGuiIO& io = ImGui::GetIO();
                        if (io.KeyShift || io.KeyCtrl) {
                            auto it = std::find(st.multiSelected.begin(), st.multiSelected.end(), i);
                            if (it != st.multiSelected.end()) st.multiSelected.erase(it);
                            else st.multiSelected.push_back(i);
                            st.selectedIdx = i;
                        } else {
                            st.multiSelected.clear();
                            st.selectedIdx = i;
                        }
                    }
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        st.renameIdx = i;
                        st.renameFocus = 1;
                        std::strncpy(st.renameBuf, obj.id.c_str(), sizeof(st.renameBuf) - 1);
                        st.renameBuf[sizeof(st.renameBuf) - 1] = '\0';
                    }
                    if (ImGui::BeginPopupContextItem("##objctx")) {
                        if (ImGui::MenuItem("Rename", "F2")) {
                            st.renameIdx = i;
                            st.renameFocus = 1;
                            std::strncpy(st.renameBuf, obj.id.c_str(), sizeof(st.renameBuf) - 1);
                            st.renameBuf[sizeof(st.renameBuf) - 1] = '\0';
                        }
                        if (ImGui::MenuItem("Duplicate")) {
                            PushUndo(st);
                            EditorObject copy = obj;
                            copy.id += "_copy";
                            copy.pos[0] += 1.0f;
                            st.objects.push_back(copy);
                            st.selectedIdx = (int)st.objects.size() - 1;
                            st.unsaved = true;
                        }
                        if (ImGui::MenuItem("Delete")) {
                            PushUndo(st);
                            st.objects.erase(st.objects.begin() + i);
                            st.selectedIdx = -1;
                            st.multiSelected.clear();
                            st.unsaved = true;
                            deleted = true;
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem(obj.visible ? "Hide" : "Show")) obj.visible = !obj.visible;
                        if (ImGui::MenuItem(obj.locked ? "Unlock" : "Lock")) obj.locked = !obj.locked;
                        ImGui::EndPopup();
                    }
                }
                ImGui::PopID();
                if (deleted) anyDeleted = true;
            };
            if (st.sceneGroupByKind) {
                std::map<std::string, std::vector<int>> groups;
                std::vector<std::string> groupOrder;
                for (int i : order) {
                    const auto& o = st.objects[i];
                    std::string key = !o.group.empty() ? ("group: " + o.group) : ("(" + o.kind + ")");
                    if (groups.find(key) == groups.end()) groupOrder.push_back(key);
                    groups[key].push_back(i);
                }
                for (const auto& key : groupOrder) {
                    if (anyDeleted) break;
                    if (ImGui::TreeNodeEx(key.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                        for (int i : groups[key]) {
                            if (anyDeleted) break;
                            drawRow(i);
                        }
                        ImGui::TreePop();
                    }
                }
            } else {
                for (int i : order) {
                    if (anyDeleted) break;
                    drawRow(i);
                }
            }
            ImGui::TreePop();
        }
        if (ImGui::TreeNode("IPD Collision")) {
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.15f, 1.0f), "Walls: %zu", st.colWalls.size());
            ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.35f, 1.0f), "Floors: %zu", st.colFloors.size());
            ImGui::TreePop();
        }
        if (ImGui::TreeNode("Camera Zones")) {
            ImGui::TextColored(ImVec4(0.35f, 0.65f, 1.0f, 1.0f), "Zones: %zu", st.camZones.size());
            ImGui::TreePop();
        }
        ImGui::End();

        // Built-in Lua Script Editor
        ImGui::Begin("Lua Editor");
        if (!st.luaLoaded) LoadLuaScript(st);
        if (ImGui::Button("Reload Script")) LoadLuaScript(st);
        ImGui::SameLine();
        if (ImGui::Button("Save Script")) SaveLuaScript(st);
        {
            int lineCnt = 1;
            for (const char* p = st.luaScriptBuf; *p; ++p) if (*p == '\n') lineCnt++;
            ImGui::SameLine();
            ImGui::TextDisabled("%d lines | %s", lineCnt, st.luaStatus.c_str());
        }
        auto appendLua = [&](const char* lbl, const char* snip) {
            if (ImGui::SmallButton(lbl)) {
                size_t curLen = std::strlen(st.luaScriptBuf);
                size_t addLen = std::strlen(snip);
                if (curLen + addLen + 2 < sizeof(st.luaScriptBuf)) {
                    std::strcat(st.luaScriptBuf, snip);
                }
            }
            ImGui::SameLine();
        };
        appendLua("+msg", "\nsh.show_message(\"Hello!\")");
        appendLua("+flag", "\nsh.set_flag(\"key\", true)");
        appendLua("+tp", "\nsh.set_player_pos(0, 0, 0)");
        appendLua("+map", "\nsh.load_map(\"map0_s01\")");
        appendLua("+trig", "\nfunction sh.on_trigger(id, kind)\n  sh.log(id .. \" \" .. kind)\nend");
        ImGui::NewLine();
        ImGui::Separator();
        ImGui::InputTextMultiline("##LuaCode", st.luaScriptBuf, sizeof(st.luaScriptBuf),
                                   ImVec2(-1.0f, -1.0f), ImGuiInputTextFlags_AllowTabInput);
        ImGui::End();

        // Models Browser
        ImGui::Begin("Models");
        ImGui::Text("Map: %s", st.currentMap.c_str());
        if (ImGui::Button("Load Full Map (.IPD)")) {
            LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
        }
        ImGui::InputTextWithHint("##ModelsFilter", "Search (e.g. THR, KATANA, .IPD)...", st.modelsFilter, sizeof(st.modelsFilter));
        ImGui::Separator();
        if (st.discAssets.empty()) {
            ImGui::TextDisabled("No .LM/.IPD found for %s", st.currentMap.c_str());
        } else {
            for (const auto& a : st.discAssets) {
                if (st.modelsFilter[0] && a.name.find(st.modelsFilter) == std::string::npos) continue;
                if (ImGui::Selectable((a.name + " (" + std::to_string(a.sizeBytes / 1024) + " KB)").c_str())) {
                    if ((a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".PLM") ||
                        (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".IPD")) {
                        LoadPreviewPlm(st, a);
                    } else if (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".TIM") {
                        LoadTIMTextureFromDisc(st, a);
                    }
                }
            }
        }
        ImGui::End();

        // Inspector
        ImGui::Begin("Inspector");
        if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
            auto& obj = st.objects[st.selectedIdx];
            ImGui::Text("Kind: %s", obj.kind.c_str());
            char idBuf[128];
            std::strncpy(idBuf, obj.id.c_str(), sizeof(idBuf) - 1); idBuf[sizeof(idBuf) - 1] = '\0';
            if (ImGui::InputText("Name", idBuf, sizeof(idBuf))) { obj.id = idBuf; st.unsaved = true; }
            ImGui::Checkbox("Visible", &obj.visible);
            ImGui::SameLine();
            ImGui::Checkbox("Locked", &obj.locked);
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
                std::vector<int> selIdx = SelectedObjectIndices(st);
                float pos3[3] = {obj.pos[0], obj.pos[1], obj.pos[2]};
                bool posEdited = ImGui::DragFloat3("Position", pos3, 0.1f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (posEdited) {
                    float d[3] = {pos3[0] - obj.pos[0], pos3[1] - obj.pos[1], pos3[2] - obj.pos[2]};
                    if (selIdx.size() > 1) {
                        for (int idx : selIdx) {
                            if (idx == st.selectedIdx) continue;
                            st.objects[idx].pos[0] += d[0];
                            st.objects[idx].pos[1] += d[1];
                            st.objects[idx].pos[2] += d[2];
                        }
                    }
                    obj.pos[0] = pos3[0]; obj.pos[1] = pos3[1]; obj.pos[2] = pos3[2];
                    st.unsaved = true;
                }
                float rot3[3] = {obj.rot[0], obj.rot[1], obj.rot[2]};
                bool rotEdited = ImGui::DragFloat3("Rotation", rot3, 1.0f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (rotEdited) {
                    float d[3] = {rot3[0] - obj.rot[0], rot3[1] - obj.rot[1], rot3[2] - obj.rot[2]};
                    if (selIdx.size() > 1) {
                        for (int idx : selIdx) {
                            if (idx == st.selectedIdx) continue;
                            st.objects[idx].rot[0] += d[0];
                            st.objects[idx].rot[1] += d[1];
                            st.objects[idx].rot[2] += d[2];
                        }
                    }
                    obj.rot[0] = rot3[0]; obj.rot[1] = rot3[1]; obj.rot[2] = rot3[2];
                    st.unsaved = true;
                }
                float scl3[3] = {obj.scale[0], obj.scale[1], obj.scale[2]};
                bool sclEdited = ImGui::DragFloat3("Scale", scl3, 0.05f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (sclEdited) {
                    float f[3] = {
                        (std::fabs(obj.scale[0]) > 1e-6f) ? scl3[0] / obj.scale[0] : 1.0f,
                        (std::fabs(obj.scale[1]) > 1e-6f) ? scl3[1] / obj.scale[1] : 1.0f,
                        (std::fabs(obj.scale[2]) > 1e-6f) ? scl3[2] / obj.scale[2] : 1.0f
                    };
                    if (selIdx.size() > 1) {
                        for (int idx : selIdx) {
                            if (idx == st.selectedIdx) continue;
                            st.objects[idx].scale[0] *= f[0];
                            st.objects[idx].scale[1] *= f[1];
                            st.objects[idx].scale[2] *= f[2];
                        }
                    }
                    obj.scale[0] = scl3[0]; obj.scale[1] = scl3[1]; obj.scale[2] = scl3[2];
                    st.unsaved = true;
                }
            }
            if (ImGui::CollapsingHeader("Q12 values")) {
                int qx = (int)std::lround(obj.pos[0] * 4096.0f);
                int qy = (int)std::lround(-obj.pos[1] * 4096.0f);
                int qz = (int)std::lround(-obj.pos[2] * 4096.0f);
                ImGui::Text("Q12: (%d, %d, %d)", qx, qy, qz);
                if (ImGui::Button("Copy Q12")) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "{\"x\": %d, \"y\": %d, \"z\": %d}", qx, qy, qz);
                    SDL_SetClipboardText(buf);
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Copied Q12 to clipboard.");
                }
            }
            if (ImGui::CollapsingHeader("Properties", ImGuiTreeNodeFlags_DefaultOpen)) {
                const char* acts[] = { "enter", "action", "load" };
                int curA = (obj.activation == "action") ? 1 : (obj.activation == "load" ? 2 : 0);
                if (ImGui::Combo("Activation", &curA, acts, 3)) { obj.activation = acts[curA]; st.unsaved = true; }
                if (ImGui::Checkbox("Once per playthrough", &obj.once)) st.unsaved = true;
                char fBuf[128], tBuf[256], cBuf[64], iBuf[64];
                std::strncpy(fBuf, obj.flag.c_str(), sizeof(fBuf)-1); fBuf[sizeof(fBuf)-1]='\0';
                std::strncpy(tBuf, obj.text.c_str(), sizeof(tBuf)-1); tBuf[sizeof(tBuf)-1]='\0';
                std::strncpy(cBuf, obj.chara.c_str(), sizeof(cBuf)-1); cBuf[sizeof(cBuf)-1]='\0';
                std::strncpy(iBuf, obj.item.c_str(), sizeof(iBuf)-1); iBuf[sizeof(iBuf)-1]='\0';
                if (ImGui::InputText("Flag", fBuf, sizeof(fBuf))) { obj.flag = fBuf; st.unsaved = true; }
                if (ImGui::InputTextMultiline("Message", tBuf, sizeof(tBuf), ImVec2(0.0f, 72.0f))) { obj.text = tBuf; st.unsaved = true; }
                if (ImGui::InputText("Chara", cBuf, sizeof(cBuf))) { obj.chara = cBuf; st.unsaved = true; }
                if (obj.kind == "spawn") {
                    ImGui::Separator();
                    ImGui::TextUnformatted("Spawn AI / State");
                    int defState = FindSpawnDefaultState(obj.chara);
                    const SpawnStateInfo* si = FindSpawnStateInfo(obj.chara);
                    int effState = (obj.spawnState >= 0) ? obj.spawnState : defState;
                    if (si) {
                        if (si->count > 0) {
                            int cur = -1;
                            for (int k = 0; k < si->count; ++k) {
                                if (si->entries[k].value == effState) { cur = k; break; }
                            }
                            static std::string preview;
                            if (cur >= 0 && obj.spawnState >= 0) {
                                preview = std::to_string(si->entries[cur].value) + " - " + si->entries[cur].label;
                            } else if (obj.spawnState < 0 && cur >= 0) {
                                preview = std::string("Default: ") + std::to_string(si->entries[cur].value) + " - " + si->entries[cur].label;
                            } else {
                                preview = "Custom: " + std::to_string(obj.spawnState);
                            }
                            if (ImGui::BeginCombo("State preset", preview.c_str())) {
                                if (ImGui::Selectable("Default (table)", obj.spawnState < 0)) { obj.spawnState = -1; st.unsaved = true; }
                                for (int k = 0; k < si->count; ++k) {
                                    std::string lbl = std::to_string(si->entries[k].value) + " - " + si->entries[k].label;
                                    bool sel = (obj.spawnState == si->entries[k].value);
                                    if (ImGui::Selectable(lbl.c_str(), sel)) { obj.spawnState = si->entries[k].value; st.unsaved = true; }
                                    if (sel) ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }
                        } else {
                            ImGui::TextDisabled("No selectable states for this chara.");
                        }
                        if (si->note) ImGui::TextWrapped("%s", si->note);
                    } else if (obj.chara.empty()) {
                        ImGui::TextDisabled("Pick a Chara name (e.g. Incubus, SplitHead, Stalker, Groaner) to see its states.");
                    } else {
                        ImGui::TextDisabled("No state table for '%s' - raw state value below.", obj.chara.c_str());
                    }
                    if (ImGui::InputInt("State##spawnState", &obj.spawnState, 1, 5)) {
                        if (obj.spawnState < -1) obj.spawnState = -1;
                        if (obj.spawnState > 255) obj.spawnState = 255;
                        st.unsaved = true;
                    }
                    if (effState >= 0) {
                        const char* lbl = SpawnStateLabel(si, effState);
                        if (lbl) ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.6f, 1.0f), "Effective: %d - %s", effState, lbl);
                        else ImGui::TextColored(ImVec4(0.95f, 0.8f, 0.45f, 1.0f), "Effective: %d - unhandled by this chara's AI", effState);
                    }
                    ImGui::TextDisabled("-1 = chara table default. Sent as model.stateStep at spawn.");
                }
                if (ImGui::InputText("Item", iBuf, sizeof(iBuf))) { obj.item = iBuf; st.unsaved = true; }
                if (obj.kind == "pickup") {
                    if (ImGui::BeginCombo("Item preset", obj.item.empty() ? "(none)" : obj.item.c_str())) {
                        for (const char* pi : kPickupItemPresets) {
                            bool sel = (obj.item == pi);
                            if (ImGui::Selectable(pi, sel)) { obj.item = pi; st.unsaved = true; }
                            if (sel) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    const char* pm = PickupWorldModelName(obj.item);
                    if (pm) ImGui::TextDisabled("World prop: %s", pm);
                    else if (!obj.item.empty()) ImGui::TextDisabled("No world prop for '%s' (GIVE may still work).", obj.item.c_str());
                }
                if (ImGui::DragInt("Room", &obj.roomIdx, 1, 0, 32)) st.unsaved = true;
                char gBuf[64];
                std::strncpy(gBuf, obj.group.c_str(), sizeof(gBuf) - 1); gBuf[sizeof(gBuf) - 1] = '\0';
                if (ImGui::InputText("Group", gBuf, sizeof(gBuf))) { obj.group = gBuf; st.unsaved = true; }
                if (obj.kind == "floor") {
                    if (ImGui::DragFloat2("Slope (x, z) per m", obj.slope, 0.01f)) st.unsaved = true;
                }
                if (obj.kind == "door") {
                    char tmBuf[64];
                    std::strncpy(tmBuf, obj.targetMap.c_str(), sizeof(tmBuf)-1); tmBuf[sizeof(tmBuf)-1]='\0';
                    bool targetChanged = false;
                    if (ImGui::InputText("Target Map", tmBuf, sizeof(tmBuf))) { obj.targetMap = tmBuf; targetChanged = true; st.unsaved = true; }
                    if (ImGui::DragInt("Target Point", &obj.targetPoint, 1, 0, 63)) { targetChanged = true; st.unsaved = true; }
                    auto resolveTargetPoint = [&](const std::string& mapName, int ptIdx, float out[3]) -> bool {
                        FILE* tf = OpenMapSourceHeader(mapName, "map_points.h");
                        if (!tf) return false;
                        char line[512];
                        int idx = 0;
                        bool hasX = false, hasZ = false;
                        float x = 0.0f, z = 0.0f;
                        while (std::fgets(line, sizeof(line), tf)) {
                            if (const char* px = std::strstr(line, ".positionX = Q12(")) { std::sscanf(px + 17, "%f", &x); hasX = true; }
                            if (const char* pz = std::strstr(line, ".positionZ = Q12(")) { std::sscanf(pz + 17, "%f", &z); z = -z; hasZ = true; }
                            if (std::strstr(line, "},") && hasX && hasZ) {
                                if (idx == ptIdx) { out[0] = x; out[1] = 0.0f; out[2] = z; std::fclose(tf); return true; }
                                idx++;
                                hasX = hasZ = false;
                            }
                        }
                        std::fclose(tf);
                        return false;
                    };
                    if (targetChanged && !obj.targetMap.empty()) {
                        float tp[3];
                        if (resolveTargetPoint(obj.targetMap, obj.targetPoint, tp)) {
                            obj.targetPos[0] = tp[0]; obj.targetPos[1] = tp[1]; obj.targetPos[2] = tp[2];
                            obj.hasTargetPos = true;
                        } else {
                            obj.hasTargetPos = false;
                        }
                    }
                    if (obj.hasTargetPos) {
                        ImGui::Text("Arrival: %.2f, %.2f", obj.targetPos[0], obj.targetPos[2]);
                    } else if (!obj.targetMap.empty()) {
                        ImGui::TextDisabled("Arrival: target point not resolved");
                    }
                }
                if (obj.kind == "weather") {
                    const char* wKinds[] = { "none", "rain", "heavy_rain", "snow", "snow_rain" };
                    int curW = 1;
                    for (int wi = 0; wi < 5; ++wi) if (obj.weatherKind == wKinds[wi]) { curW = wi; break; }
                    if (ImGui::Combo("Weather", &curW, wKinds, 5)) { obj.weatherKind = wKinds[curW]; st.unsaved = true; }
                }
            }
            if ((!obj.chara.empty() || obj.kind == "model") && ImGui::Button("Open in Model viewer")) {
                if (!obj.chara.empty()) {
                    for (const auto& cd : kCharaList) {
                        if (obj.chara == cd.name) { LoadPreviewChara(st, cd); break; }
                    }
                } else {
                    int fi = FindDiscAssetFileIdx(st, obj.id);
                    if (fi >= 0) {
                        for (const auto& a : st.discAssets) {
                            if (a.fileIdx == fi) { LoadPreviewPlm(st, a); break; }
                        }
                    }
                }
            }
            if (!st.multiSelected.empty()) {
                ImGui::TextDisabled("%d selected (shift-click or drag a rectangle in the view)",
                                    (int)SelectedObjectIndices(st).size());
            }
            if (ImGui::Button("Mirror X")) { PushUndo(st); obj.pos[0] = -obj.pos[0]; st.unsaved = true; }
            ImGui::SameLine();
            if (ImGui::Button("Mirror Z")) { PushUndo(st); obj.pos[2] = -obj.pos[2]; st.unsaved = true; }
            ImGui::SameLine();
            if (ImGui::Button("Drop to floor")) DropSelectedToFloor(st);
            if (ImGui::Button("Duplicate")) {
                PushUndo(st);
                EditorObject copy = obj;
                copy.id += "_copy";
                copy.pos[0] += 1.0f;
                st.objects.push_back(copy);
                st.selectedIdx = (int)st.objects.size() - 1;
                st.unsaved = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete")) {
                PushUndo(st);
                st.objects.erase(st.objects.begin() + st.selectedIdx);
                st.selectedIdx = -1;
                st.multiSelected.clear();
                st.unsaved = true;
            }
        } else if (st.selectedPointIdx >= 0 && st.selectedPointIdx < (int)st.mapPoints.size()) {
            const auto& mp = st.mapPoints[st.selectedPointIdx];
            ImGui::TextColored(ImVec4(0.35f, 0.88f, 1.0f, 1.0f), "Map Point #%d", mp.idx);
            ImGui::TextDisabled("arrival / door / trigger point (map_points.h)");
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Details", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("Index:      %d", mp.idx);
                ImGui::Text("Position:   %.3f, %.3f m", mp.x, mp.z);
                ImGui::Text("Param 0:    %d", mp.param0);
                ImGui::Text("Param 1:    %d", mp.param1);
                int qx = (int)std::lround(mp.x * 4096.0f);
                int qz = (int)std::lround(-mp.z * 4096.0f);
                ImGui::Text("Q12:        (%d, %d)", qx, qz);
                if (ImGui::Button("Fly Here")) {
                    st.camPos[0] = mp.x; st.camPos[1] = 6.0f; st.camPos[2] = mp.z + 8.0f;
                    st.camPitch = -0.45f; st.camYaw = 0.0f;
                }
                ImGui::SameLine();
                if (ImGui::Button("Copy Q12")) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "{\"x\": %d, \"z\": %d}", qx, qz);
                    SDL_SetClipboardText(buf);
                }
                if (ImGui::Button("Copy as Lua")) {
                    char buf[192];
                    std::snprintf(buf, sizeof(buf), "-- map point %d\nsh.set_player_pos(%.2f, 0.0, %.2f)", mp.idx, mp.x, mp.z);
                    SDL_SetClipboardText(buf);
                }
            }
        } else if (st.selectedEventIdx >= 0 && st.selectedEventIdx < (int)st.mapEvents.size()) {
            const auto& ev = st.mapEvents[st.selectedEventIdx];
            ImVec4 col = (ev.kind == "door") ? ImVec4(1.0f, 0.62f, 0.22f, 1.0f)
                       : (ev.kind == "fmv" ? ImVec4(1.0f, 0.88f, 0.35f, 1.0f)
                       : (ev.kind == "item" ? ImVec4(0.88f, 0.50f, 1.0f, 1.0f)
                       : ImVec4(0.45f, 0.85f, 1.0f, 1.0f)));
            ImGui::TextColored(col, "%s", ev.label.c_str());
            ImGui::TextDisabled("event of the map's data (MAP_EVENTS[%d])", ev.idx);
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Details", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("Name:          event_%d", ev.idx);
                ImGui::Text("Kind:          %s", ev.kind.c_str());
                ImGui::Text("Trigger:       %s", ev.triggerType.empty() ? "-" : ev.triggerType.c_str());
                ImGui::Text("Map point:     %d", ev.poi);
                ImGui::Text("Required flag: %s", ev.reqFlag.empty() ? "-" : ev.reqFlag.c_str());
                ImGui::TextWrapped("Complete flag: %s", ev.flag.empty() ? "-" : ev.flag.c_str());
                ImGui::Text("Sys_state/par: %s / %d", ev.sysState.empty() ? "-" : ev.sysState.c_str(), ev.param);
                if (!ev.targetMap.empty()) ImGui::Text("Target map:    %s", ev.targetMap.c_str());
                if (ev.hasPos) {
                    int qx = (int)std::lround(ev.x * 4096.0f);
                    int qz = (int)std::lround(-ev.z * 4096.0f);
                    ImGui::Text("point %.3f, %.3f m", ev.x, -ev.z);
                    ImGui::Text("Q12: (%d, %d)", qx, qz);
                    ImGui::Separator();
                    ImGui::TextDisabled("Copy as");
                    if (ImGui::Button("events.json entry")) {
                        char buf[512];
                        std::snprintf(buf, sizeof(buf),
                            "{\"index\": %d, \"required_flag\": \"%s\", \"complete_flag\": \"%s\", \"map_point\": %d, \"sys_state\": \"%s\", \"param\": %d, \"target_map\": \"%s\"}",
                            ev.idx, ev.reqFlag.c_str(), ev.flag.c_str(), ev.poi, ev.sysState.c_str(), ev.param, ev.targetMap.c_str());
                        SDL_SetClipboardText(buf);
                    }
                    if (ImGui::Button("points.json entry")) {
                        char buf[256];
                        std::snprintf(buf, sizeof(buf), "{\"index\": %d, \"x\": %.4f, \"z\": %.4f, \"x_q12\": %d, \"z_q12\": %d}",
                            ev.poi, ev.x, -ev.z, qx, qz);
                        SDL_SetClipboardText(buf);
                    }
                    if (ImGui::Button("events.lua handler")) {
                        char buf[256];
                        std::snprintf(buf, sizeof(buf), "-- event_%d (%s)\nfunction on_event_%d()\n  sh.show_message(\"%s\")\nend",
                            ev.idx, ev.flag.c_str(), ev.idx, ev.label.c_str());
                        SDL_SetClipboardText(buf);
                    }
                    if (ImGui::Button("{ x, y, z }")) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "{ %.3f, 0.000, %.3f }", ev.x, -ev.z);
                        SDL_SetClipboardText(buf);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("[x, y, z]")) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "[%.3f, 0.000, %.3f]", ev.x, -ev.z);
                        SDL_SetClipboardText(buf);
                    }
                    if (ImGui::Button("Fly Here")) {
                        st.camPos[0] = ev.x; st.camPos[1] = 5.0f; st.camPos[2] = ev.z + 7.0f;
                        st.camPitch = -0.45f; st.camYaw = 0.0f;
                    }
                }
            }
        } else if (st.selectedSpawnIdx >= 0 && st.selectedSpawnIdx < (int)st.mapSpawns.size()) {
            const auto& sp = st.mapSpawns[st.selectedSpawnIdx];
            ImGui::TextColored(ImVec4(0.98f, 0.50f, 0.78f, 1.0f), "%s [%d:%d] %s",
                               sp.chara.c_str(), sp.group, sp.slot, sp.difficulty.c_str());
            ImGui::TextDisabled("spawn of the map's data (chara_spawns.h)");
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Details", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("Character:  %s", sp.chara.c_str());
                ImGui::Text("Group/slot: %d / %d", sp.group, sp.slot);
                ImGui::Text("Difficulty: %s", sp.difficulty.c_str());
                ImGui::Text("%.3f, %.3f m  rot %.1f deg", sp.x, sp.z, sp.rotDeg);
                int qx = (int)std::lround(sp.x * 4096.0f);
                int qz = (int)std::lround(-sp.z * 4096.0f);
                ImGui::Text("Q12: (%d, %d)", qx, qz);
                if (ImGui::Button("Copy as Lua")) {
                    char buf[256];
                    std::snprintf(buf, sizeof(buf), "sh.chara_spawn(\"%s\", %d, %d, %d, 0, 7) -- (%.1f, %.1f)",
                                  sp.chara.c_str(), sp.group, qx, qz, sp.x, sp.z);
                    SDL_SetClipboardText(buf);
                }
                ImGui::SameLine();
                if (ImGui::Button("Copy JSON")) {
                    char buf[256];
                    std::snprintf(buf, sizeof(buf), "{\"x\": %.2f, \"z\": %.2f, \"rot\": %.1f, \"chara\": \"%s\", \"x_q12\": %d, \"z_q12\": %d}",
                                  sp.x, sp.z, sp.rotDeg, sp.chara.c_str(), qx, qz);
                    SDL_SetClipboardText(buf);
                }
            }
        } else if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
            auto& wi = st.worldInstances[st.selectedWorldIdx];
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "%s", wi.name.c_str());
            ImGui::TextDisabled("World piece of the map (.IPD instance)");
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Details", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("Cell: (%d, %d)", wi.cellX, wi.cellZ);
                ImGui::Text("Archive: %s", wi.isGlobal ? "Global (*_GLB.PLM)" : "Local (.IPD LM)");
                float prevP[3] = { wi.pos[0], wi.pos[1], wi.pos[2] };
                bool wiDragged = ImGui::DragFloat3("Position (m)", wi.pos, 0.1f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (wiDragged) {
                    float dx = wi.pos[0] - prevP[0];
                    float dy = wi.pos[1] - prevP[1];
                    float dz = wi.pos[2] - prevP[2];
                    for (size_t vi = wi.vStart; vi < wi.vEnd && vi < st.loadedMeshVerts.size(); ++vi) {
                        st.loadedMeshVerts[vi].x += dx;
                        st.loadedMeshVerts[vi].y += dy;
                        st.loadedMeshVerts[vi].z += dz;
                    }
                    wi.minB[0] += dx; wi.maxB[0] += dx;
                    wi.minB[1] += dy; wi.maxB[1] += dy;
                    wi.minB[2] += dz; wi.maxB[2] += dz;
                }
                int qx = (int)std::lround(wi.pos[0] * 4096.0f);
                int qy = (int)std::lround(-wi.pos[1] * 4096.0f);
                int qz = (int)std::lround(-wi.pos[2] * 4096.0f);
                ImGui::Text("Q12: (%d, %d, %d)", qx, qy, qz);
                if (ImGui::Button("Copy Q12")) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "{\"x\": %d, \"y\": %d, \"z\": %d}", qx, qy, qz);
                    SDL_SetClipboardText(buf);
                }
                ImGui::SameLine();
                if (ImGui::Button("Copy as Lua")) {
                    char buf[192];
                    std::snprintf(buf, sizeof(buf), "-- %s\nsh.set_player_pos(%.2f, %.2f, %.2f)",
                                  wi.name.c_str(), wi.pos[0], wi.pos[1], wi.pos[2]);
                    SDL_SetClipboardText(buf);
                }
                ImGui::SameLine();
                bool isHidden = false;
                for (const auto& o : st.objects) {
                    if (o.kind == "hidden" && o.id == wi.name) { isHidden = true; break; }
                }
                if (!isHidden) {
                    if (ImGui::Button("Hide piece")) {
                        PushUndo(st);
                        EditorObject ho;
                        ho.id = wi.name;
                        ho.kind = "hidden";
                        ho.pos[0] = wi.pos[0]; ho.pos[1] = wi.pos[1]; ho.pos[2] = wi.pos[2];
                        st.objects.push_back(ho);
                        st.unsaved = true;
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Hid %s", wi.name.c_str());
                    }
                } else {
                    if (ImGui::Button("Show piece")) {
                        PushUndo(st);
                        for (int oi = (int)st.objects.size() - 1; oi >= 0; --oi) {
                            if (st.objects[oi].kind == "hidden" && st.objects[oi].id == wi.name)
                                st.objects.erase(st.objects.begin() + oi);
                        }
                        st.unsaved = true;
                    }
                }
            }
        } else {
            ImGui::TextDisabled("No object selected.");
        }
        ImGui::End();

        // Layers
        ImGui::Begin("Layers");
        ImGui::Checkbox("Grid", &st.showGrid);
        ImGui::Checkbox("Ground / Asphalt", &st.showGround);
        ImGui::Checkbox("Wireframe", &st.showWireframe);
        ImGui::Checkbox("Models", &st.showModels);
        ImGui::Checkbox("Collision", &st.showCollision);
        ImGui::Checkbox("Cameras", &st.showCameras);
        ImGui::Checkbox("Billboards / Foliage", &st.showBillboards);
        ImGui::Checkbox("Rooms", &st.showRooms);
        ImGui::Checkbox("World objects", &st.showWorldObjects);
        ImGui::Checkbox("Spawns", &st.showSpawns);
        ImGui::Checkbox("Doors", &st.showDoors);
        ImGui::Checkbox("Events", &st.showEvents);
        ImGui::Checkbox("Map points", &st.showMapPoints);
        ImGui::Checkbox("Fog preview", &st.weatherFog);
        ImGui::End();

        // Cameras
        ImGui::Begin("Cameras");
        ImGui::DragFloat3("FreeCam Pos", st.camPos, 0.25f);
        ImGui::SliderFloat("Fly Speed", &st.camSpeed, 1.0f, 30.0f);
        ImGui::SliderFloat("Lens FOV", &st.camFov, 25.0f, 100.0f);
        ImGui::Separator();
        ImGui::Checkbox("Show Camera Zones", &st.showCameras); ImGui::SameLine();
        ImGui::Checkbox("Live PiP", &st.showCamPiP);
        ImGui::Text("Zones (vc_road_data.h): %zu", st.camZones.size());
        st.camPiPRect = ImVec4(0, 0, 0, 0);
        if (st.selectedCamZone >= 0 && st.selectedCamZone < (int)st.camZones.size()) {
            auto& z = st.camZones[st.selectedCamZone];
            ImGui::Text("Selected #%d (%s)", st.selectedCamZone, z.camType.c_str());
            ImGui::DragFloat("SW Min X", &z.swMinX, 0.25f); ImGui::DragFloat("SW Max X", &z.swMaxX, 0.25f);
            ImGui::DragFloat("SW Min Z", &z.swMinZ, 0.25f); ImGui::DragFloat("SW Max Z", &z.swMaxZ, 0.25f);
            ImGui::DragFloat("RD Min X", &z.rdMinX, 0.25f); ImGui::DragFloat("RD Max X", &z.rdMaxX, 0.25f);
            ImGui::DragFloat("RD Min Z", &z.rdMinZ, 0.25f); ImGui::DragFloat("RD Max Z", &z.rdMaxZ, 0.25f);
            if (ImGui::Button("Fly to Zone")) {
                st.camPos[0] = (z.swMinX + z.swMaxX) * 0.5f;
                st.camPos[1] = 18.0f;
                st.camPos[2] = (z.swMinZ + z.swMaxZ) * 0.5f + 18.0f;
                st.camPitch = -0.65f;
                st.camYaw = 0.0f;
            }
            if (st.showCamPiP) {
                ImVec2 pipPos = ImGui::GetCursorScreenPos();
                ImVec2 pipSize(std::max(120.0f, ImGui::GetContentRegionAvail().x), 130.0f);
                st.camPiPRect = ImVec4(pipPos.x, pipPos.y, pipSize.x, pipSize.y);
                ImGui::Dummy(pipSize);
            }
        }
        ImGui::Separator();
        ImGui::BeginChild("##CamZoneList", ImVec2(0, 180), true);
        for (int i = 0; i < (int)st.camZones.size(); ++i) {
            char label[96];
            std::snprintf(label, sizeof(label), "Zone %d (%s)", i, st.camZones[i].camType.c_str());
            if (ImGui::Selectable(label, st.selectedCamZone == i)) {
                st.selectedCamZone = i;
            }
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::Text("Mod camera zones (objects):");
        if (ImGui::Button("New camera zone")) {
            PushUndo(st);
            EditorObject co;
            co.id = "cam_" + std::to_string(st.objects.size() + 1);
            co.kind = "camera";
            co.pos[0] = st.camPos[0]; co.pos[1] = 0.0f; co.pos[2] = st.camPos[2];
            co.scale[0] = 6.0f; co.scale[1] = 2.0f; co.scale[2] = 6.0f;
            st.objects.push_back(co);
            st.selectedIdx = (int)st.objects.size() - 1;
            st.unsaved = true;
        }
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            auto& o = st.objects[i];
            if (o.kind != "camera") continue;
            std::string lbl = o.id + "##camobj" + std::to_string(i);
            if (ImGui::Selectable(lbl.c_str(), st.selectedIdx == i)) {
                st.multiSelected.clear();
                st.selectedIdx = i;
                st.selectedCamZone = -1;
                st.selectedWorldIdx = -1; st.selectedEventIdx = -1; st.selectedSpawnIdx = -1; st.selectedPointIdx = -1;
            }
        }
        if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size() && st.objects[st.selectedIdx].kind == "camera") {
            auto& co = st.objects[st.selectedIdx];
            ImGui::DragFloat3("Cam Pos", co.pos, 0.25f);
            ImGui::DragFloat3("Zone half-size", co.scale, 0.25f);
            ImGui::DragFloat3("Cam Rot (pitch, yaw)", co.rot, 1.0f);
            if (ImGui::Button("Fly to camera")) {
                st.camPos[0] = co.pos[0]; st.camPos[1] = co.pos[1] + 1.6f; st.camPos[2] = co.pos[2];
                st.camYaw = co.rot[1] * 3.14159265f / 180.0f;
                st.camPitch = 0.0f;
            }
            if (st.showCamPiP) {
                ImVec2 pipPos = ImGui::GetCursorScreenPos();
                ImVec2 pipSize(std::max(120.0f, ImGui::GetContentRegionAvail().x), 130.0f);
                st.camPiPRect = ImVec4(pipPos.x, pipPos.y, pipSize.x, pipSize.y);
                ImGui::Dummy(pipSize);
            }
        }
        ImGui::End();

        // Mesh
        ImGui::Begin("Mesh");
        ImGui::Text("Loaded: %s", st.loadedMeshName.empty() ? "(none)" : st.loadedMeshName.c_str());
        ImGui::Text("Vertices: %zu | Tris: %zu", st.loadedMeshVerts.size(), st.loadedMeshTris.size());
        if (ImGui::Button("Scan meshes")) ScanModMeshes(st);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110);
        ImGui::InputText("##NewMeshName", st.newMeshNameBuf, sizeof(st.newMeshNameBuf));
        ImGui::SameLine();
        if (ImGui::Button("New mesh")) {
            std::string nm = st.newMeshNameBuf;
            if (!nm.empty()) {
                EditorState::ModMesh m;
                m.name = nm;
                SaveModMesh(st, m);
                ScanModMeshes(st);
                int idx = -1;
                for (int i = 0; i < (int)st.modMeshes.size(); ++i)
                    if (st.modMeshes[i].name == nm) { idx = i; break; }
                if (idx >= 0) {
                    st.loadedMeshVerts.clear();
                    st.loadedMeshTris.clear();
                    st.loadedMeshName = nm;
                    st.openModMesh = idx;
                    st.unsaved = true;
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "New mesh '%s'", nm.c_str());
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Save mesh") && st.openModMesh >= 0) {
            if (SaveOpenModMesh(st))
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Saved mesh '%s'", st.modMeshes[st.openModMesh].name.c_str());
        }
        if (st.openModMesh >= 0 && st.openModMesh < (int)st.modMeshes.size()) {
            ImGui::SameLine();
            if (ImGui::Button("Place in world")) {
                PushUndo(st);
                EditorObject mo;
                mo.id = st.modMeshes[st.openModMesh].name;
                mo.kind = "mesh";
                mo.pos[0] = mo.pos[1] = mo.pos[2] = 0.0f;
                st.objects.push_back(mo);
                st.selectedIdx = (int)st.objects.size() - 1;
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Placed mesh '%s' in the world", mo.id.c_str());
            }
        }
        ImGui::SetNextItemWidth(170);
        const char* curEditSel = (st.openModMesh >= 0 && st.openModMesh < (int)st.modMeshes.size())
            ? st.modMeshes[st.openModMesh].name.c_str() : "(map geometry)";
        if (ImGui::BeginCombo("Edit mesh", curEditSel)) {
            if (ImGui::Selectable("(map geometry)", st.openModMesh == -1)) {
                st.openModMesh = -1;
                LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
            }
            for (int i = 0; i < (int)st.modMeshes.size(); ++i) {
                if (ImGui::Selectable(st.modMeshes[i].name.c_str(), st.openModMesh == i)) {
                    OpenModMesh(st, i);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::Separator();
        ImGui::Text("Add 3D Primitive (uses preview .TIM):");
        auto addQuad = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                           float x2, float y2, float z2, float x3, float y3, float z3) {
            u32 b = (u32)st.loadedMeshVerts.size();
            st.loadedMeshVerts.push_back({x0, y0, z0});
            st.loadedMeshVerts.push_back({x1, y1, z1});
            st.loadedMeshVerts.push_back({x2, y2, z2});
            st.loadedMeshVerts.push_back({x3, y3, z3});
            st.loadedMeshTris.push_back({b, b + 1, b + 2, 0, 0, 1, 0, 1, 1, st.previewTex});
            st.loadedMeshTris.push_back({b, b + 2, b + 3, 0, 0, 1, 1, 0, 1, st.previewTex});
        };
        if (ImGui::Button("+ Quad")) { PushUndo(st);
            float cx = st.camPos[0], cy = 0.05f, cz = st.camPos[2];
            addQuad(cx - 2, cy, cz - 2, cx + 2, cy, cz - 2, cx + 2, cy, cz + 2, cx - 2, cy, cz + 2);
            st.unsaved = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Box")) { PushUndo(st);
            float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2], s = 1.0f;
            addQuad(cx-s, cy, cz+s, cx+s, cy, cz+s, cx+s, cy+2*s, cz+s, cx-s, cy+2*s, cz+s);
            addQuad(cx+s, cy, cz-s, cx-s, cy, cz-s, cx-s, cy+2*s, cz-s, cx+s, cy+2*s, cz-s);
            addQuad(cx-s, cy, cz-s, cx-s, cy, cz+s, cx-s, cy+2*s, cz+s, cx-s, cy+2*s, cz-s);
            addQuad(cx+s, cy, cz+s, cx+s, cy, cz-s, cx+s, cy+2*s, cz-s, cx+s, cy+2*s, cz+s);
            addQuad(cx-s, cy+2*s, cz+s, cx+s, cy+2*s, cz+s, cx+s, cy+2*s, cz-s, cx-s, cy+2*s, cz-s);
            st.unsaved = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Stairs")) { PushUndo(st);
            float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2];
            for (int i = 0; i < 6; ++i) {
                float y0 = cy + i * 0.25f, y1 = y0 + 0.25f;
                float z0 = cz + i * 0.4f, z1 = z0 + 0.4f;
                addQuad(cx - 1.5f, y1, z0, cx + 1.5f, y1, z0, cx + 1.5f, y1, z1, cx - 1.5f, y1, z1);
                addQuad(cx - 1.5f, y0, z0, cx + 1.5f, y0, z0, cx + 1.5f, y1, z0, cx - 1.5f, y1, z0);
            }
            st.unsaved = true;
        }
        if (ImGui::Button("+ Wall Strip")) { PushUndo(st);
            float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2];
            addQuad(cx - 3, cy, cz, cx + 3, cy, cz, cx + 3, cy + 3, cz, cx - 3, cy + 3, cz);
            st.unsaved = true;
        }
        ImGui::Separator();
        if (ImGui::Button("Import GLB")) { PushUndo(st);
            fs::path inGlb = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "import_model.glb";
            cgltf_options opts{};
            cgltf_data* gdata = nullptr;
            if (cgltf_parse_file(&opts, inGlb.string().c_str(), &gdata) == cgltf_result_success &&
                cgltf_load_buffers(&opts, gdata, inGlb.string().c_str()) == cgltf_result_success) {
                int addedV = 0, addedT = 0;
                for (cgltf_size mi = 0; mi < gdata->meshes_count; ++mi) {
                    const cgltf_mesh& mesh = gdata->meshes[mi];
                    for (cgltf_size pi = 0; pi < mesh.primitives_count; ++pi) {
                        const cgltf_primitive& prim = mesh.primitives[pi];
                        const cgltf_accessor* posAcc = nullptr;
                        for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                            if (prim.attributes[ai].type == cgltf_attribute_type_position) {
                                posAcc = prim.attributes[ai].data; break;
                            }
                        }
                        if (!posAcc || !prim.indices) continue;
                        u32 baseV = (u32)st.loadedMeshVerts.size();
                        for (cgltf_size vi = 0; vi < posAcc->count; ++vi) {
                            float xyz[3] = {0,0,0};
                            cgltf_accessor_read_float(posAcc, vi, xyz, 3);
                            st.loadedMeshVerts.push_back({xyz[0] + st.camPos[0], xyz[1], xyz[2] + st.camPos[2]});
                            addedV++;
                        }
                        for (cgltf_size ii = 0; ii + 2 < prim.indices->count; ii += 3) {
                            u32 i0 = (u32)cgltf_accessor_read_index(prim.indices, ii + 0);
                            u32 i1 = (u32)cgltf_accessor_read_index(prim.indices, ii + 1);
                            u32 i2 = (u32)cgltf_accessor_read_index(prim.indices, ii + 2);
                            st.loadedMeshTris.push_back({baseV + i0, baseV + i1, baseV + i2, 0,0, 1,0, 1,1, st.previewTex});
                            addedT++;
                        }
                    }
                }
                cgltf_free(gdata);
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Imported GLB: %d verts, %d tris.", addedV, addedT);
            } else {
                if (gdata) cgltf_free(gdata);
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Put GLB at %s", inGlb.string().c_str());
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Import OBJ")) { PushUndo(st);
            fs::path inObj = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "import_mesh.obj";
            FILE* f = std::fopen(inObj.string().c_str(), "rb");
            if (f) {
                u32 baseV = (u32)st.loadedMeshVerts.size();
                char line[512];
                int addedV = 0, addedT = 0;
                while (std::fgets(line, sizeof(line), f)) {
                    if (line[0] == 'v' && line[1] == ' ') {
                        float x = 0, y = 0, z = 0;
                        if (std::sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) {
                            st.loadedMeshVerts.push_back({x + st.camPos[0], y, z + st.camPos[2]});
                            addedV++;
                        }
                    } else if (line[0] == 'f' && line[1] == ' ') {
                        unsigned a = 0, b = 0, c = 0;
                        if (std::sscanf(line + 2, "%u %u %u", &a, &b, &c) == 3 && a > 0 && b > 0 && c > 0) {
                            st.loadedMeshTris.push_back({baseV + a - 1, baseV + b - 1, baseV + c - 1, 0,0, 1,0, 1,1, st.previewTex});
                            addedT++;
                        }
                    }
                }
                std::fclose(f);
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Imported %d verts, %d tris from import_mesh.obj", addedV, addedT);
            } else {
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Put OBJ at %s", inObj.string().c_str());
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Export OBJ")) {
            std::error_code ec;
            fs::path dir = fs::path("mods") / st.currentMod / "maps" / st.currentMap;
            fs::create_directories(dir, ec);
            fs::path outObj = dir / "exported_mesh.obj";
            FILE* f = std::fopen(outObj.string().c_str(), "wb");
            if (f) {
                for (const auto& v : st.loadedMeshVerts) std::fprintf(f, "v %.4f %.4f %.4f\n", v.x, v.y, v.z);
                for (const auto& t : st.loadedMeshTris)  std::fprintf(f, "f %u %u %u\n", t.i0 + 1, t.i1 + 1, t.i2 + 1);
                std::fclose(f);
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Exported %s", outObj.string().c_str());
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Shift UV +0.1")) { PushUndo(st);
            for (auto& t : st.loadedMeshTris) { t.u0 += 0.1f; t.u1 += 0.1f; t.u2 += 0.1f; }
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Shifted UVs +0.1");
        }
        ImGui::SameLine();
        if (ImGui::Button("Raise +0.2m")) { PushUndo(st);
            for (auto& v : st.loadedMeshVerts) v.y += 0.2f;
        }
        ImGui::SameLine();
        if (ImGui::Button("Lower -0.2m")) { PushUndo(st);
            for (auto& v : st.loadedMeshVerts) v.y -= 0.2f;
        }
        if (st.selectedVertIdx >= 0 && st.selectedVertIdx < (int)st.loadedMeshVerts.size()) {
            auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
            float xyz[3] = {sv.x, sv.y, sv.z};
            bool svEdited = ImGui::DragFloat3("Vertex Pos", xyz, 0.05f);
            if (ImGui::IsItemActivated()) PushUndo(st);
            if (svEdited) { sv.x = xyz[0]; sv.y = xyz[1]; sv.z = xyz[2]; }
        }
        if (st.part == PartMode::Faces) {
            if (ImGui::Button("Select All Faces")) {
                st.selectedFaces.clear();
                for (int i = 0; i < (int)st.loadedMeshTris.size(); ++i) st.selectedFaces.push_back(i);
                st.selectedTriIdx = st.selectedFaces.empty() ? -1 : 0;
            }
            ImGui::SameLine();
            if (ImGui::Button("Select None")) {
                st.selectedFaces.clear();
                st.selectedTriIdx = -1;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%zu face(s) selected (shift-click adds)", SelectedFaceIndices(st).size());
        }
        if (st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size()) {
            auto& ft = st.loadedMeshTris[st.selectedTriIdx];
            if (ImGui::Button("Paint Selected Face(s)") && st.previewTex != 0) { PushUndo(st);
                std::vector<int> faces = SelectedFaceIndices(st);
                for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris[fi].texId = st.previewTex;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Painted %zu face(s) with %s", faces.size(), st.previewTexName.c_str());
            }
            ImGui::SameLine();
            if (ImGui::Button("Extrude")) { PushUndo(st);
                std::vector<int> faces = SelectedFaceIndices(st);
                std::sort(faces.begin(), faces.end(), std::greater<int>());
                for (int fi : faces) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    EditorState::MeshTri orig = st.loadedMeshTris[fi];
                    auto a = st.loadedMeshVerts[orig.i0];
                    auto b = st.loadedMeshVerts[orig.i1];
                    auto c = st.loadedMeshVerts[orig.i2];
                    float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
                    float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
                    float nx = uy*vz - uz*vy, ny = uz*vx - ux*vz, nz = ux*vy - uy*vx;
                    float nl = std::sqrt(nx*nx + ny*ny + nz*nz);
                    if (nl > 1e-5f) { nx /= nl; ny /= nl; nz /= nl; } else { nx = 0; ny = 1; nz = 0; }
                    float dist = 0.5f;
                    u32 na = (u32)st.loadedMeshVerts.size();
                    st.loadedMeshVerts.push_back({a.x + nx*dist, a.y + ny*dist, a.z + nz*dist});
                    st.loadedMeshVerts.push_back({b.x + nx*dist, b.y + ny*dist, b.z + nz*dist});
                    st.loadedMeshVerts.push_back({c.x + nx*dist, c.y + ny*dist, c.z + nz*dist});
                    u32 nb = na + 1, nc = na + 2;
                    st.loadedMeshTris[fi] = {na, nb, nc, orig.u0, orig.v0, orig.u1, orig.v1, orig.u2, orig.v2, orig.texId};
                    auto addSide = [&](u32 p0, u32 p1, u32 q1, u32 q0) {
                        st.loadedMeshTris.push_back({p0, p1, q1, 0,0, 1,0, 1,1, orig.texId});
                        st.loadedMeshTris.push_back({p0, q1, q0, 0,0, 1,1, 0,1, orig.texId});
                    };
                    addSide(orig.i0, orig.i1, nb, na);
                    addSide(orig.i1, orig.i2, nc, nb);
                    addSide(orig.i2, orig.i0, na, nc);
                }
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Extruded %zu face(s) by 0.5m.", faces.size());
            }
            ImGui::SameLine();
            if (ImGui::Button("Knife (Split)")) { PushUndo(st);
                EditorState::MeshTri orig = st.loadedMeshTris[st.selectedTriIdx];
                auto a = st.loadedMeshVerts[orig.i0];
                auto b = st.loadedMeshVerts[orig.i1];
                auto c = st.loadedMeshVerts[orig.i2];
                u32 m = (u32)st.loadedMeshVerts.size();
                st.loadedMeshVerts.push_back({(a.x+b.x+c.x)/3.0f, (a.y+b.y+c.y)/3.0f, (a.z+b.z+c.z)/3.0f});
                float mu = (orig.u0+orig.u1+orig.u2)/3.0f, mv = (orig.v0+orig.v1+orig.v2)/3.0f;
                st.loadedMeshTris[st.selectedTriIdx] = {orig.i0, orig.i1, m, orig.u0, orig.v0, orig.u1, orig.v1, mu, mv, orig.texId};
                st.loadedMeshTris.push_back({orig.i1, orig.i2, m, orig.u1, orig.v1, orig.u2, orig.v2, mu, mv, orig.texId});
                st.loadedMeshTris.push_back({orig.i2, orig.i0, m, orig.u2, orig.v2, orig.u0, orig.v0, mu, mv, orig.texId});
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Split face #%d into 3 triangles.", st.selectedTriIdx);
            }
            ImGui::SameLine();
            if (ImGui::Button("Flip")) { PushUndo(st);
                for (int fi : SelectedFaceIndices(st)) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    auto& tr = st.loadedMeshTris[fi];
                    std::swap(tr.i1, tr.i2); std::swap(tr.u1, tr.u2); std::swap(tr.v1, tr.v2);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete Face(s)")) { PushUndo(st);
                std::vector<int> faces = SelectedFaceIndices(st);
                std::sort(faces.begin(), faces.end(), std::greater<int>());
                for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris.erase(st.loadedMeshTris.begin() + fi);
                st.selectedTriIdx = -1;
                st.selectedFaces.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Duplicate Faces")) { PushUndo(st);
                std::vector<int> faces = SelectedFaceIndices(st);
                std::vector<int> copies;
                for (int fi : faces) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    st.loadedMeshTris.push_back(st.loadedMeshTris[fi]);
                    copies.push_back((int)st.loadedMeshTris.size() - 1);
                }
                st.selectedFaces = copies;
                if (!copies.empty()) st.selectedTriIdx = copies.back();
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Duplicated %zu face(s) in place", copies.size());
            }
            ImGui::SameLine();
            if (ImGui::Button("Split Longest Edge")) { PushUndo(st);
                EditorState::MeshTri tr = st.loadedMeshTris[st.selectedTriIdx];
                auto d2 = [&](u32 a, u32 b) {
                    const auto& va = st.loadedMeshVerts[a];
                    const auto& vb = st.loadedMeshVerts[b];
                    float dx = va.x - vb.x, dy = va.y - vb.y, dz = va.z - vb.z;
                    return dx * dx + dy * dy + dz * dz;
                };
                u32 ea = tr.i0, eb = tr.i1;
                float best = d2(tr.i0, tr.i1);
                if (d2(tr.i1, tr.i2) > best) { best = d2(tr.i1, tr.i2); ea = tr.i1; eb = tr.i2; }
                if (d2(tr.i2, tr.i0) > best) { best = d2(tr.i2, tr.i0); ea = tr.i2; eb = tr.i0; }
                const auto& va = st.loadedMeshVerts[ea];
                const auto& vb = st.loadedMeshVerts[eb];
                u32 m = (u32)st.loadedMeshVerts.size();
                st.loadedMeshVerts.push_back({(va.x + vb.x) * 0.5f, (va.y + vb.y) * 0.5f, (va.z + vb.z) * 0.5f});
                int splitCount = 0;
                size_t n = st.loadedMeshTris.size();
                for (size_t ti = 0; ti < n; ++ti) {
                    EditorState::MeshTri t = st.loadedMeshTris[ti];
                    u32 p[3] = { t.i0, t.i1, t.i2 };
                    int ia = -1, ib = -1;
                    for (int k = 0; k < 3; ++k) {
                        if (p[k] == ea) ia = k;
                        if (p[k] == eb) ib = k;
                    }
                    if (ia < 0 || ib < 0) continue;
                    int ic = 3 - ia - ib;
                    bool forward = ((ia + 1) % 3 == ib);
                    int kA = forward ? ia : ib;
                    int kB = forward ? ib : ia;
                    float uv[3][2] = { {t.u0, t.v0}, {t.u1, t.v1}, {t.u2, t.v2} };
                    float um = (uv[kA][0] + uv[kB][0]) * 0.5f;
                    float vm = (uv[kA][1] + uv[kB][1]) * 0.5f;
                    st.loadedMeshTris[ti] = { p[kA], m, p[ic], uv[kA][0], uv[kA][1], um, vm, uv[ic][0], uv[ic][1], t.texId };
                    st.loadedMeshTris.push_back({ m, p[kB], p[ic], um, vm, uv[kB][0], uv[kB][1], uv[ic][0], uv[ic][1], t.texId });
                    splitCount++;
                }
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Split edge: %d triangle(s) cut", splitCount);
            }
            if (st.openModMesh >= 0 && st.openModMesh < (int)st.modMeshes.size()) {
                ImGui::SameLine();
                if (ImGui::Button("Separate Faces")) { PushUndo(st);
                    std::vector<int> faces = SelectedFaceIndices(st);
                    if (!faces.empty()) {
                        std::string baseName = st.modMeshes[st.openModMesh].name;
                        std::string newName;
                        for (int n = 1; ; ++n) {
                            newName = baseName + "_part_" + std::to_string(n);
                            bool exists = false;
                            for (const auto& mm : st.modMeshes) if (mm.name == newName) { exists = true; break; }
                            if (!exists) break;
                        }
                        EditorState::ModMesh part;
                        part.name = newName;
                        std::unordered_map<u32, u32> remap;
                        for (int fi : faces) {
                            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                            const auto& t = st.loadedMeshTris[fi];
                            u32 src[3] = { t.i0, t.i1, t.i2 };
                            u32 dst[3];
                            for (int k = 0; k < 3; ++k) {
                                auto it = remap.find(src[k]);
                                if (it == remap.end()) {
                                    u32 ni = (u32)part.verts.size();
                                    part.verts.push_back(st.loadedMeshVerts[src[k]]);
                                    remap[src[k]] = ni;
                                    dst[k] = ni;
                                } else {
                                    dst[k] = it->second;
                                }
                            }
                            part.tris.push_back({ dst[0], dst[1], dst[2], t.u0, t.v0, t.u1, t.v1, t.u2, t.v2, t.texId });
                        }
                        if (!part.tris.empty()) {
                            SaveModMesh(st, part);
                            st.modMeshes.push_back(part);
                            std::sort(faces.begin(), faces.end(), std::greater<int>());
                            for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris.erase(st.loadedMeshTris.begin() + fi);
                            st.selectedTriIdx = -1;
                            st.selectedFaces.clear();
                            EditorObject mo;
                            mo.id = newName;
                            mo.kind = "mesh";
                            st.objects.push_back(mo);
                            st.unsaved = true;
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Separated %zu face(s) into mesh '%s'", part.tris.size(), newName.c_str());
                        }
                    }
                }
            }
            if (st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size()) {
                auto& tr = st.loadedMeshTris[st.selectedTriIdx];
                float uv0[2] = {tr.u0, tr.v0}, uv1[2] = {tr.u1, tr.v1}, uv2[2] = {tr.u2, tr.v2};
                bool uv0Changed = ImGui::DragFloat2("UV0", uv0, 0.01f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv0Changed) { tr.u0 = uv0[0]; tr.v0 = uv0[1]; }
                bool uv1Changed = ImGui::DragFloat2("UV1", uv1, 0.01f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv1Changed) { tr.u1 = uv1[0]; tr.v1 = uv1[1]; }
                bool uv2Changed = ImGui::DragFloat2("UV2", uv2, 0.01f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv2Changed) { tr.u2 = uv2[0]; tr.v2 = uv2[1]; }
            }
        }
        if (ImGui::Button("Subdivide Face(s)")) {
            std::vector<int> faces = SelectedFaceIndices(st);
            if (!faces.empty()) {
                PushUndo(st);
                int done = 0;
                for (int fi : faces) {
                    if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
                    EditorState::MeshTri orig = st.loadedMeshTris[fi];
                    const auto a = st.loadedMeshVerts[orig.i0];
                    const auto b = st.loadedMeshVerts[orig.i1];
                    const auto c = st.loadedMeshVerts[orig.i2];
                    u32 base = (u32)st.loadedMeshVerts.size();
                    st.loadedMeshVerts.push_back({(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f});
                    st.loadedMeshVerts.push_back({(b.x + c.x) * 0.5f, (b.y + c.y) * 0.5f, (b.z + c.z) * 0.5f});
                    st.loadedMeshVerts.push_back({(c.x + a.x) * 0.5f, (c.y + a.y) * 0.5f, (c.z + a.z) * 0.5f});
                    float abu = (orig.u0 + orig.u1) * 0.5f, abv = (orig.v0 + orig.v1) * 0.5f;
                    float bcu = (orig.u1 + orig.u2) * 0.5f, bcv = (orig.v1 + orig.v2) * 0.5f;
                    float cau = (orig.u2 + orig.u0) * 0.5f, cav = (orig.v2 + orig.v0) * 0.5f;
                    st.loadedMeshTris[fi] = {orig.i0, base + 0, base + 2, orig.u0, orig.v0, abu, abv, cau, cav, orig.texId};
                    st.loadedMeshTris.push_back({base + 0, orig.i1, base + 1, abu, abv, orig.u1, orig.v1, bcu, bcv, orig.texId});
                    st.loadedMeshTris.push_back({base + 2, base + 1, orig.i2, cau, cav, bcu, bcv, orig.u2, orig.v2, orig.texId});
                    st.loadedMeshTris.push_back({base + 0, base + 1, base + 2, abu, abv, bcu, bcv, cau, cav, orig.texId});
                    done++;
                }
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Subdivided %d face(s) into 4 triangles each", done);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Weld 1mm")) {
            if (st.loadedMeshVerts.size() > 20000) {
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Weld: mesh too large (use it on a mod mesh)");
            } else {
                PushUndo(st);
                const float tol = 0.001f;
                std::vector<int> remap(st.loadedMeshVerts.size(), -1);
                std::vector<EditorState::MeshVert> out;
                for (size_t i = 0; i < st.loadedMeshVerts.size(); ++i) {
                    int found = -1;
                    for (size_t j = 0; j < out.size(); ++j) {
                        float dx = out[j].x - st.loadedMeshVerts[i].x;
                        float dy = out[j].y - st.loadedMeshVerts[i].y;
                        float dz = out[j].z - st.loadedMeshVerts[i].z;
                        if (dx * dx + dy * dy + dz * dz <= tol * tol) { found = (int)j; break; }
                    }
                    if (found < 0) { found = (int)out.size(); out.push_back(st.loadedMeshVerts[i]); }
                    remap[i] = found;
                }
                std::vector<EditorState::MeshTri> tris;
                for (auto t : st.loadedMeshTris) {
                    t.i0 = (u32)remap[t.i0]; t.i1 = (u32)remap[t.i1]; t.i2 = (u32)remap[t.i2];
                    if (t.i0 == t.i1 || t.i1 == t.i2 || t.i0 == t.i2) continue;
                    tris.push_back(t);
                }
                int merged = (int)st.loadedMeshVerts.size() - (int)out.size();
                st.loadedMeshVerts = out;
                st.loadedMeshTris = tris;
                st.selectedVertIdx = -1;
                st.selectedTriIdx = -1;
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Weld: merged %d vertices", merged);
            }
        }
        {
            auto mirrorMesh = [&](int axis) {
                PushUndo(st);
                for (auto& v : st.loadedMeshVerts) {
                    if (axis == 0) v.x = -v.x;
                    else if (axis == 1) v.y = -v.y;
                    else v.z = -v.z;
                }
                for (auto& t : st.loadedMeshTris) {
                    std::swap(t.i1, t.i2); std::swap(t.u1, t.u2); std::swap(t.v1, t.v2);
                }
                st.unsaved = true;
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Mirrored mesh on %c", "XYZ"[axis]);
            };
            if (ImGui::Button("Mirror mesh X")) mirrorMesh(0);
            ImGui::SameLine();
            if (ImGui::Button("Mirror mesh Y")) mirrorMesh(1);
            ImGui::SameLine();
            if (ImGui::Button("Mirror mesh Z")) mirrorMesh(2);
        }
        if (ImGui::Button("Clear Mesh")) { PushUndo(st);
            st.loadedMeshVerts.clear();
            st.loadedMeshTris.clear();
            st.loadedMeshName.clear();
        }
        ImGui::End();

        // Textures
        ImGui::Begin("Textures");
        if (st.previewTex != 0) {
            ImGui::Text("%s (%dx%d)", st.previewTexName.c_str(), st.previewTexW, st.previewTexH);
            float avail = ImGui::GetContentRegionAvail().x;
            float scale = (st.previewTexW > 0) ? std::min(avail / (float)st.previewTexW, 256.0f / (float)st.previewTexH) : 1.0f;
            ImGui::Image((ImTextureID)(intptr_t)st.previewTex, ImVec2(st.previewTexW * scale, st.previewTexH * scale));
            if (ImGui::Button("Paint Untextured Faces")) {
                int painted = 0;
                for (auto& t : st.loadedMeshTris) {
                    if (t.texId == 0) { t.texId = st.previewTex; painted++; }
                }
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Painted %d untextured tris with %s.",
                              painted, st.previewTexName.c_str());
            }
            ImGui::SameLine();
            if (ImGui::Button("Brush from selected face") && st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size()) {
                const auto& tr = st.loadedMeshTris[st.selectedTriIdx];
                if (tr.texId != 0) {
                    st.previewTex = tr.texId;
                    st.previewTexName = TexKeyForId(st, tr.texId);
                    auto sz = st.texSizeCache.find(tr.texId);
                    if (sz != st.texSizeCache.end()) { st.previewTexW = sz->second.first; st.previewTexH = sz->second.second; }
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Brush: %s", st.previewTexName.c_str());
                }
            }
            if (ImGui::Button("Export TIM (.tga)")) {
                const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
                TimInfo ti;
                if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
                    std::vector<u32> rgba;
                    TimDecodeRGBA(ti, 0, rgba);
                    std::string tname = TimBaseName(ta->name);
                    std::error_code ec;
                    fs::path dir = fs::path("mods") / st.currentMod / "textures";
                    fs::create_directories(dir, ec);
                    fs::path out = dir / (tname + ".tga");
                    if (WriteTgaRGBA(out.string(), ti.w, ti.h, rgba))
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Exported %s (%dx%d)", out.string().c_str(), ti.w, ti.h);
                } else {
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Pick a .TIM from the list first");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Import TGA -> loose TIM")) {
                const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
                TimInfo ti;
                if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
                    std::string tname = TimBaseName(ta->name);
                    fs::path in = fs::path("mods") / st.currentMod / "textures" / (tname + ".tga");
                    int iw = 0, ih = 0;
                    std::vector<u32> img;
                    if (ReadTgaRGBA(in.string(), iw, ih, img) && TimImportRGBA(ti, 0, img, iw, ih)) {
                        std::error_code ec;
                        fs::path outDir = fs::path("gamedata/load/BG");
                        fs::create_directories(outDir, ec);
                        fs::path out = outDir / (tname + ".TIM");
                        FILE* f = std::fopen(out.string().c_str(), "wb");
                        if (f) {
                            std::fwrite(ti.raw.data(), 1, ti.raw.size(), f);
                            std::fclose(f);
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Wrote loose TIM %s", out.string().c_str());
                        }
                    } else {
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Put edited TGA at %s", in.string().c_str());
                    }
                } else {
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Pick a .TIM from the list first");
                }
            }
            if (ImGui::Button("Export hi-res PNG")) {
                const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
                TimInfo ti;
                if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
                    std::vector<u32> rgba;
                    TimDecodeRGBA(ti, 0, rgba);
                    std::string tname = TimBaseName(ta->name);
                    std::string out = HiresPiecePath(tname, ti.w, ti.h);
                    std::error_code ec;
                    fs::create_directories(fs::path(out).parent_path(), ec);
                    if (WritePngRGBA(out, ti.w, ti.h, rgba))
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Wrote hi-res override %s", out.c_str());
                } else {
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Pick a .TIM from the list first");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Import TGA -> hi-res PNG")) {
                const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
                TimInfo ti;
                if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
                    std::string tname = TimBaseName(ta->name);
                    fs::path in = fs::path("mods") / st.currentMod / "textures" / (tname + ".tga");
                    int iw = 0, ih = 0;
                    std::vector<u32> img;
                    if (ReadTgaRGBA(in.string(), iw, ih, img)) {
                        // Same piece rect as the native page, but at the TGA's own resolution.
                        char pieceName[96];
                        std::snprintf(pieceName, sizeof(pieceName), "0_0_%d_%d.png", ti.w - 1, ti.h - 1);
                        fs::path outDir = fs::path("gamedata") / "load" / "BG" / tname;
                        std::error_code ec;
                        fs::create_directories(outDir, ec);
                        fs::path out = outDir / pieceName;
                        if (WritePngRGBA(out.string(), iw, ih, img))
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Wrote hi-res override %s (%dx%d)", out.string().c_str(), iw, ih);
                    } else {
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Put edited TGA at %s", in.string().c_str());
                    }
                } else {
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Pick a .TIM from the list first");
                }
            }
        } else {
            ImGui::TextDisabled("Click any .TIM below (or in Models) to preview");
        }
        ImGui::Separator();
        ImGui::Text("TIMs (click = brush):");
        ImGui::InputTextWithHint("##TexFilter", "Filter (e.g. THR, BG)...", st.texFilter, sizeof(st.texFilter));
        ImGui::BeginChild("##TimList", ImVec2(0, 180), true);
        for (const auto& a : st.discAssets) {
            if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
            if (st.texFilter[0] && a.name.find(st.texFilter) == std::string::npos) continue;
            if (ImGui::Selectable(a.name.c_str(), st.previewTexName == a.name)) {
                LoadTIMTextureFromDisc(st, a);
            }
        }
        ImGui::EndChild();
        ImGui::End();

        // Collision
        ImGui::Begin("Collision");
        ImGui::Checkbox("Show Collision Overlay", &st.showCollision);
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.15f, 1.0f), "Walls (subcells): %zu", st.colWalls.size());
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.35f, 1.0f), "Floors (surfaces): %zu", st.colFloors.size());
        ImGui::TextDisabled("Orange = walls (0.5m band)");
        ImGui::TextDisabled("Green  = floor height markers");
        ImGui::Separator();
        if (ImGui::Button("+ Floor")) {
            st.objects.push_back({"floor_" + std::to_string(st.objects.size() + 1), "floor", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {4.0f, 0.2f, 4.0f}});
            st.selectedIdx = (int)st.objects.size() - 1;
            st.unsaved = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Wall")) {
            st.objects.push_back({"wall_" + std::to_string(st.objects.size() + 1), "wall", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {4.0f, 2.0f, 0.2f}});
            st.selectedIdx = (int)st.objects.size() - 1;
            st.unsaved = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Auto-Col from Mesh")) {
            int added = 0;
            for (size_t ti = 0; ti + 1 < st.loadedMeshTris.size() && added < 256; ti += 16) {
                const auto& t = st.loadedMeshTris[ti];
                const auto& a = st.loadedMeshVerts[t.i0];
                const auto& b = st.loadedMeshVerts[t.i1];
                const auto& c = st.loadedMeshVerts[t.i2];
                float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
                float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
                float ny = uz * vx - ux * vz;
                float nl = std::sqrt((uy*vz-uz*vy)*(uy*vz-uz*vy) + ny*ny + (ux*vy-uy*vx)*(ux*vy-uy*vx));
                if (nl > 1e-4f) {
                    if (std::fabs(ny / nl) > 0.65f) {
                        st.colFloors.push_back({(a.x+b.x+c.x)/3.0f, (a.y+b.y+c.y)/3.0f, (a.z+b.z+c.z)/3.0f});
                    } else {
                        st.colWalls.push_back({a.x, a.y, a.z, b.x, b.y, b.z});
                    }
                    added++;
                }
            }
            st.showCollision = true;
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Auto-generated %d collision sample(s) from mesh.", added);
        }
        ImGui::Separator();
        if (ImGui::Button(st.tool == ToolKind::ColFloor ? "[Floor tool: click corner 1/2]" : "Floor tool (2 clicks)")) {
            st.tool = (st.tool == ToolKind::ColFloor) ? ToolKind::None : ToolKind::ColFloor;
            st.toolPoints.clear();
            if (st.tool == ToolKind::ColFloor)
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Collision floor: click two opposite corners on the ground (Esc cancels)");
        }
        ImGui::SameLine();
        if (ImGui::Button(st.tool == ToolKind::ColWall ? "[Wall tool: click corner 1/2]" : "Wall tool (2 clicks)")) {
            st.tool = (st.tool == ToolKind::ColWall) ? ToolKind::None : ToolKind::ColWall;
            st.toolPoints.clear();
            if (st.tool == ToolKind::ColWall)
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Collision wall: click two opposite corners on the ground (Esc cancels)");
        }
        if (ImGui::Button("From selected faces")) {
            int created = CollisionFromFaces(st, false);
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created %d collision object(s) from the selected face(s)", created);
        }
        ImGui::SameLine();
        if (ImGui::Button("From all faces")) {
            int created = CollisionFromFaces(st, true);
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created %d collision object(s) from the mesh", created);
        }
        ImGui::Checkbox("Ground probe (hover the mesh)", &st.groundProbe);
        ImGui::End();

        // Weather & Fog panel
        ImGui::Begin("Weather");
        ImGui::Checkbox("Enable Fog (live)", &st.weatherFog);
        ImGui::ColorEdit3("Fog Color", st.fogColor);
        ImGui::SliderFloat("Fog Start", &st.fogStart, 0.0f, 80.0f);
        ImGui::SliderFloat("Fog End", &st.fogEnd, 5.0f, 180.0f);
        ImGui::SliderFloat("Ambient", &st.ambientLight, 0.1f, 2.0f);
        const char* wModes[] = { "Clear", "Rain", "Snow", "Otherworld" };
        ImGui::Combo("Preset", &st.weatherMode, wModes, 4);
        if (ImGui::Button("SH1 Fog Day")) { st.weatherFog = true; st.fogColor[0]=0.45f; st.fogColor[1]=0.46f; st.fogColor[2]=0.48f; st.fogStart=6.0f; st.fogEnd=40.0f; }
        ImGui::SameLine();
        if (ImGui::Button("Otherworld Dark")) { st.weatherFog = true; st.fogColor[0]=0.06f; st.fogColor[1]=0.04f; st.fogColor[2]=0.05f; st.fogStart=3.0f; st.fogEnd=22.0f; }
        ImGui::End();

        // 2D UV Editor panel
        ImGui::Begin("UV Editor");
        if (st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size()) {
            auto& tri = st.loadedMeshTris[st.selectedTriIdx];
            ImGui::Text("Face #%d  (Tex ID: %u)", st.selectedTriIdx, (unsigned)tri.texId);
            ImVec2 uvPos = ImGui::GetCursorScreenPos();
            float sz = std::max(140.0f, std::min(ImGui::GetContentRegionAvail().x, 220.0f));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(uvPos, ImVec2(uvPos.x + sz, uvPos.y + sz), IM_COL32(28, 30, 36, 255));
            if (tri.texId != 0) {
                dl->AddImage((ImTextureID)(intptr_t)tri.texId, uvPos, ImVec2(uvPos.x + sz, uvPos.y + sz));
            }
            dl->AddRect(uvPos, ImVec2(uvPos.x + sz, uvPos.y + sz), IM_COL32(110, 120, 140, 255));
            float* us[3] = { &tri.u0, &tri.u1, &tri.u2 };
            float* vs[3] = { &tri.v0, &tri.v1, &tri.v2 };
            ImVec2 pts[3];
            for (int k = 0; k < 3; ++k) pts[k] = ImVec2(uvPos.x + (*us[k]) * sz, uvPos.y + (*vs[k]) * sz);
            dl->AddTriangle(pts[0], pts[1], pts[2], IM_COL32(255, 220, 65, 255), 2.0f);
            for (int k = 0; k < 3; ++k) dl->AddCircleFilled(pts[k], 5.0f, IM_COL32(65, 195, 255, 255));
            ImGui::InvisibleButton("##UVCanvas", ImVec2(sz, sz));
            if (ImGui::IsItemActivated()) PushUndo(st);
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                ImVec2 mp = ImGui::GetIO().MousePos;
                float nu = std::clamp((mp.x - uvPos.x) / sz, 0.0f, 1.0f);
                float nv = std::clamp((mp.y - uvPos.y) / sz, 0.0f, 1.0f);
                int bestK = 0; float bestD = 1e9f;
                for (int k = 0; k < 3; ++k) {
                    float d = (pts[k].x - mp.x)*(pts[k].x - mp.x) + (pts[k].y - mp.y)*(pts[k].y - mp.y);
                    if (d < bestD) { bestD = d; bestK = k; }
                }
                *us[bestK] = nu; *vs[bestK] = nv;
            }
            {
                float uv0v[2] = {tri.u0, tri.v0};
                bool uv0c = ImGui::DragFloat2("UV0", uv0v, 0.01f, 0.0f, 1.0f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv0c) { tri.u0 = uv0v[0]; tri.v0 = uv0v[1]; }
            }
            {
                float uv1v[2] = {tri.u1, tri.v1};
                bool uv1c = ImGui::DragFloat2("UV1", uv1v, 0.01f, 0.0f, 1.0f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv1c) { tri.u1 = uv1v[0]; tri.v1 = uv1v[1]; }
            }
            {
                float uv2v[2] = {tri.u2, tri.v2};
                bool uv2c = ImGui::DragFloat2("UV2", uv2v, 0.01f, 0.0f, 1.0f);
                if (ImGui::IsItemActivated()) PushUndo(st);
                if (uv2c) { tri.u2 = uv2v[0]; tri.v2 = uv2v[1]; }
            }
            if (ImGui::Button("Fit")) { PushUndo(st);
                tri.u0 = 0.0f; tri.v0 = 0.0f; tri.u1 = 1.0f; tri.v1 = 0.0f; tri.u2 = 1.0f; tri.v2 = 1.0f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Turn 90")) { PushUndo(st);
                float cu = (tri.u0 + tri.u1 + tri.u2) / 3.0f, cv = (tri.v0 + tri.v1 + tri.v2) / 3.0f;
                auto rot = [&](float& u, float& v) {
                    float du = u - cu, dv = v - cv;
                    u = cu - dv;
                    v = cv + du;
                };
                rot(tri.u0, tri.v0); rot(tri.u1, tri.v1); rot(tri.u2, tri.v2);
            }
            ImGui::SameLine();
            if (ImGui::Button("Mirror U")) { PushUndo(st);
                tri.u0 = 1.0f - tri.u0; tri.u1 = 1.0f - tri.u1; tri.u2 = 1.0f - tri.u2;
            }
            ImGui::SameLine();
            if (ImGui::Button("Mirror V")) { PushUndo(st);
                tri.v0 = 1.0f - tri.v0; tri.v1 = 1.0f - tri.v1; tri.v2 = 1.0f - tri.v2;
            }
            ImGui::SameLine();
            if (ImGui::Button("Half")) { PushUndo(st);
                float cu = (tri.u0 + tri.u1 + tri.u2) / 3.0f, cv = (tri.v0 + tri.v1 + tri.v2) / 3.0f;
                tri.u0 = cu + (tri.u0 - cu) * 0.5f; tri.v0 = cv + (tri.v0 - cv) * 0.5f;
                tri.u1 = cu + (tri.u1 - cu) * 0.5f; tri.v1 = cv + (tri.v1 - cv) * 0.5f;
                tri.u2 = cu + (tri.u2 - cu) * 0.5f; tri.v2 = cv + (tri.v2 - cv) * 0.5f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Double")) { PushUndo(st);
                float cu = (tri.u0 + tri.u1 + tri.u2) / 3.0f, cv = (tri.v0 + tri.v1 + tri.v2) / 3.0f;
                tri.u0 = cu + (tri.u0 - cu) * 2.0f; tri.v0 = cv + (tri.v0 - cv) * 2.0f;
                tri.u1 = cu + (tri.u1 - cu) * 2.0f; tri.v1 = cv + (tri.v1 - cv) * 2.0f;
                tri.u2 = cu + (tri.u2 - cu) * 2.0f; tri.v2 = cv + (tri.v2 - cv) * 2.0f;
            }
        } else {
            ImGui::TextDisabled("Select a face in Mesh (Fac mode) to edit its UVs here.");
        }
        ImGui::End();

        // Grid & point
        ImGui::Begin("Grid & point");
        ImGui::Checkbox("Snap to grid", &st.snapGrid);
        ImGui::DragFloat("Snap step (m)", &st.snapStep, 0.05f, 0.05f, 4.0f);
        ImGui::Separator();
        if (ImGui::Button("Top")) { st.camPitch = -1.5f; st.camYaw = 0.0f; }
        ImGui::SameLine();
        if (ImGui::Button("Front")) { st.camPitch = 0.0f; st.camYaw = 0.0f; }
        ImGui::SameLine();
        if (ImGui::Button("Side")) { st.camPitch = 0.0f; st.camYaw = 1.5708f; }
        ImGui::End();

        // Mod
        ImGui::Begin("Mod");
        ImGui::Text("Mod ID: %s", st.currentMod.c_str());
        ImGui::Text("Map: %s", st.currentMap.c_str());
        ImGui::Text("Billboards in view: %zu", st.billboards.size());
        if (ImGui::Button("Save (Ctrl+S)")) SaveModObjects(st);
        ImGui::SameLine();
        if (ImGui::Button("Play Mod")) {
            SaveModObjects(st);
            std::string cmd = "start \"\" SilentHillPC.exe --mod " + st.currentMod;
            std::system(cmd.c_str());
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Launched SilentHillPC.exe --mod %s", st.currentMod.c_str());
        }
        ImGui::SetNextItemWidth(220);
        ImGui::InputTextWithHint("##SyncTo", "Sync to folder (optional)", st.syncToDir, sizeof(st.syncToDir));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("After each save the files are also copied to this folder (maps/<map>/..., meshes/...)");
        ImGui::Separator();
        ImGui::Text("Stories (mod.json):");
        {
            fs::path mj = fs::path("mods") / st.currentMod / "mod.json";
            std::string text;
            FILE* f = std::fopen(mj.string().c_str(), "rb");
            if (f) {
                char buf[4096];
                size_t n;
                while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
                std::fclose(f);
            }
            std::string defaultStory;
            {
                size_t dp = text.find("\"default_story\"");
                if (dp != std::string::npos) {
                    size_t c = text.find(':', dp);
                    size_t q1 = (c != std::string::npos) ? text.find('"', c + 1) : std::string::npos;
                    if (q1 != std::string::npos) {
                        size_t q2 = text.find('"', q1 + 1);
                        if (q2 != std::string::npos) defaultStory = text.substr(q1 + 1, q2 - q1 - 1);
                    }
                }
            }
            size_t sp = text.find("\"stories\"");
            if (sp != std::string::npos) {
                size_t p = text.find('[', sp);
                while (p != std::string::npos && p < text.size() && text[p] != ']') {
                    size_t ob = text.find('{', p);
                    if (ob == std::string::npos) break;
                    int depth = 0;
                    size_t q = ob;
                    for (; q < text.size(); ++q) {
                        if (text[q] == '{') depth++;
                        else if (text[q] == '}') { depth--; if (depth == 0) { q++; break; } }
                    }
                    std::string obj = text.substr(ob, q - ob);
                    auto field = [&](const char* key) -> std::string {
                        std::string needle = std::string("\"") + key + "\"";
                        size_t k = obj.find(needle);
                        if (k == std::string::npos) return "";
                        size_t c = obj.find(':', k + needle.size());
                        if (c == std::string::npos) return "";
                        size_t q1 = obj.find('"', c + 1);
                        if (q1 == std::string::npos) return "";
                        size_t q2 = obj.find('"', q1 + 1);
                        if (q2 == std::string::npos) return "";
                        return obj.substr(q1 + 1, q2 - q1 - 1);
                    };
                    std::string sid = field("id"), stitle = field("title"), sstart = field("start_map");
                    std::string lbl = sid + " - " + stitle + " (" + sstart + ")" + (sid == defaultStory ? "  [default]" : "");
                    ImGui::BulletText("%s", lbl.c_str());
                    ImGui::SameLine();
                    std::string btn = "Set default##story_" + sid;
                    if (ImGui::SmallButton(btn.c_str())) {
                        std::string needle = "\"default_story\"";
                        size_t dpos = text.find(needle);
                        if (dpos != std::string::npos) {
                            size_t c = text.find(':', dpos);
                            size_t q1 = (c != std::string::npos) ? text.find('"', c + 1) : std::string::npos;
                            size_t q2 = (q1 != std::string::npos) ? text.find('"', q1 + 1) : std::string::npos;
                            if (q1 != std::string::npos && q2 != std::string::npos)
                                text.replace(q1 + 1, q2 - q1 - 1, sid);
                        } else {
                            size_t brace = text.find('{');
                            if (brace != std::string::npos)
                                text.insert(brace + 1, "\n  \"default_story\": \"" + sid + "\",");
                        }
                        FILE* wf = std::fopen(mj.string().c_str(), "wb");
                        if (wf) { std::fwrite(text.data(), 1, text.size(), wf); std::fclose(wf); }
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Default story: %s", sid.c_str());
                    }
                    p = q;
                    while (p < text.size() && text[p] != '{' && text[p] != ']') p++;
                }
            } else {
                ImGui::TextDisabled("No stories array in mod.json");
            }
            static char storyId[64] = "extra", storyTitle[64] = "Extra", storyStart[64] = "";
            ImGui::SetNextItemWidth(80); ImGui::InputText("##SId", storyId, sizeof(storyId)); ImGui::SameLine();
            ImGui::SetNextItemWidth(100); ImGui::InputText("##STitle", storyTitle, sizeof(storyTitle)); ImGui::SameLine();
            ImGui::SetNextItemWidth(90); ImGui::InputText("##SMap", storyStart, sizeof(storyStart)); ImGui::SameLine();
            if (ImGui::Button("Add story")) {
                size_t stp = text.find("\"stories\"");
                if (stp != std::string::npos) {
                    size_t lb = text.find('[', stp);
                    if (lb != std::string::npos) {
                        int depth = 0;
                        size_t rb = lb;
                        for (; rb < text.size(); ++rb) {
                            if (text[rb] == '[') depth++;
                            else if (text[rb] == ']') { depth--; if (depth == 0) break; }
                        }
                        if (rb < text.size()) {
                            std::string entry = std::string("{\"id\": \"") + storyId + "\", \"title\": \"" + storyTitle + "\", \"start_map\": \"" + (storyStart[0] ? storyStart : st.currentMap) + "\"}";
                            bool empty = true;
                            for (size_t k = lb + 1; k < rb; ++k) {
                                if (text[k] != ' ' && text[k] != '\n' && text[k] != '\r' && text[k] != '\t') { empty = false; break; }
                            }
                            std::string ins = empty ? ("\n    " + entry + "\n  ") : (",\n    " + entry + "\n  ");
                            text.insert(rb, ins);
                            FILE* wf = std::fopen(mj.string().c_str(), "wb");
                            if (wf) { std::fwrite(text.data(), 1, text.size(), wf); std::fclose(wf); }
                            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Added story '%s'", storyId);
                        }
                    }
                }
            }
        }
        ImGui::Separator();
        ImGui::Text("Create / Open Story Mod");
        ImGui::InputText("Id", st.newModIdBuf, sizeof(st.newModIdBuf));
        ImGui::InputText("Name", st.newModNameBuf, sizeof(st.newModNameBuf));
        if (ImGui::Button("Create mod.json")) {
            std::error_code ec;
            fs::path modDir = fs::path("mods") / st.newModIdBuf;
            fs::create_directories(modDir / "maps" / st.currentMap, ec);
            fs::create_directories(modDir / "scripts", ec);
            fs::create_directories(modDir / "text" / "en", ec);
            FILE* mf = std::fopen((modDir / "mod.json").string().c_str(), "wb");
            if (mf) {
                std::fprintf(mf,
                    "{\n  \"format\": 1,\n  \"id\": \"%s\",\n  \"name\": \"%s\",\n  \"version\": \"0.1.0\",\n  \"gameplay\": true,\n  \"scripts\": true,\n  \"stories\": [\n    {\n      \"id\": \"main\",\n      \"title\": \"%s\",\n      \"start_map\": \"%s\"\n    }\n  ]\n}\n",
                    st.newModIdBuf, st.newModNameBuf, st.newModNameBuf, st.currentMap.c_str());
                std::fclose(mf);
                st.currentMod = st.newModIdBuf;
                LoadModObjects(st);
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created mods/%s/mod.json", st.newModIdBuf);
            }
        }
        ImGui::Separator();
        if (ImGui::Button("Open Mods Folder")) {
            std::error_code mkEc;
            fs::create_directories("mods", mkEc);
            std::system("start \"\" explorer mods");
        }
        ImGui::SameLine();
        if (ImGui::Button("Scan Mod Files")) {
            std::error_code fEc;
            int fileCount = 0;
            fs::path mRoot = fs::path("mods") / st.currentMod;
            if (fs::exists(mRoot, fEc)) {
                for (const auto& entry : fs::recursive_directory_iterator(mRoot, fEc)) {
                    if (entry.is_regular_file()) fileCount++;
                }
            }
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Mod '%s' contains %d file(s).", st.currentMod.c_str(), fileCount);
        }
        ImGui::Separator();
        ImGui::Text("Installed Mods (mods/):");
        std::error_code mEc;
        if (fs::exists("mods", mEc)) {
            for (const auto& entry : fs::directory_iterator("mods", mEc)) {
                if (!entry.is_directory()) continue;
                std::string mid = entry.path().filename().string();
                if (fs::exists(entry.path() / "mod.json", mEc)) {
                    if (ImGui::Selectable(mid.c_str(), st.currentMod == mid)) {
                        if (st.currentMod != mid) {
                            if (st.unsaved) {
                                st.pendingSwitchKind = 2;
                                st.pendingSwitchId = mid;
                            } else {
                                st.currentMod = mid;
                                LoadModObjects(st);
                                LoadLuaScript(st);
                                ScanModMeshes(st);
                                st.openModMesh = -1;
                                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Switched to mod '%s'", mid.c_str());
                            }
                        }
                    }
                }
            }
        }
        ImGui::Separator();
        {
            static char renameBuf[64] = "";
            static std::string renameLast;
            if (renameLast != st.currentMod) {
                std::strncpy(renameBuf, st.currentMod.c_str(), sizeof(renameBuf) - 1);
                renameBuf[sizeof(renameBuf) - 1] = '\0';
                renameLast = st.currentMod;
            }
            ImGui::SetNextItemWidth(140);
            ImGui::InputText("##ModRename", renameBuf, sizeof(renameBuf));
            ImGui::SameLine();
            if (ImGui::Button("Rename mod")) {
                std::string newId = renameBuf;
                std::error_code ec;
                fs::path oldDir = fs::path("mods") / st.currentMod;
                fs::path newDir = fs::path("mods") / newId;
                if (!newId.empty() && newId != st.currentMod &&
                    newId.find_first_of("\\/:*?\"<>| ") == std::string::npos &&
                    fs::exists(oldDir, ec) && !fs::exists(newDir, ec)) {
                    fs::rename(oldDir, newDir, ec);
                    if (!ec) {
                        // Update "id" in mod.json.
                        fs::path mj = newDir / "mod.json";
                        FILE* f = std::fopen(mj.string().c_str(), "rb");
                        if (f) {
                            std::string text;
                            char buf[4096];
                            size_t n;
                            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
                            std::fclose(f);
                            std::string oldNeedle = "\"id\": \"" + st.currentMod + "\"";
                            std::string newNeedle = "\"id\": \"" + newId + "\"";
                            size_t pos = text.find(oldNeedle);
                            if (pos != std::string::npos) {
                                text.replace(pos, oldNeedle.size(), newNeedle);
                                f = std::fopen(mj.string().c_str(), "wb");
                                if (f) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
                            }
                        }
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Renamed mod to '%s'", newId.c_str());
                        st.currentMod = newId;
                        renameLast.clear();
                        LoadModObjects(st);
                        ScanModMeshes(st);
                        st.openModMesh = -1;
                    } else {
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Rename failed (folder exists or in use)");
                    }
                } else {
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Invalid mod id or target exists");
                }
            }
            ImGui::Separator();
            ImGui::Text("Backups (.editor_backups):");
            std::error_code ec;
            fs::path bRoot = fs::path("mods") / st.currentMod / ".editor_backups";
            std::vector<std::string> backups;
            if (fs::exists(bRoot, ec)) {
                for (const auto& e : fs::directory_iterator(bRoot, ec))
                    if (e.is_directory(ec)) backups.push_back(e.path().filename().string());
            }
            std::sort(backups.begin(), backups.end(), std::greater<std::string>());
            int shown = 0;
            for (const auto& b : backups) {
                if (shown++ >= 8) break;
                ImGui::Text("%s", b.c_str());
                ImGui::SameLine();
                std::string btn = "Restore##" + b;
                if (ImGui::SmallButton(btn.c_str())) {
                    fs::path src = bRoot / b / "maps" / st.currentMap / "editor_objects.json";
                    fs::path dst = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "editor_objects.json";
                    if (fs::exists(src, ec)) {
                        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
                        LoadModObjects(st);
                        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Restored backup %s", b.c_str());
                    }
                }
            }
            if (backups.empty()) ImGui::TextDisabled("none");
            if (ImGui::Button("Unused meshes")) {
                std::set<std::string> used;
                fs::path mapsDir = fs::path("mods") / st.currentMod / "maps";
                if (fs::exists(mapsDir, ec)) {
                    for (const auto& me : fs::directory_iterator(mapsDir, ec)) {
                        fs::path f = me.path() / "editor_objects.json";
                        FILE* mf = std::fopen(f.string().c_str(), "rb");
                        if (!mf) continue;
                        char lb[1024];
                        while (std::fgets(lb, sizeof(lb), mf)) {
                            if (std::strstr(lb, "\"kind\": \"mesh\"") == nullptr) continue;
                            const char* idp = std::strstr(lb, "\"id\": \"");
                            if (idp) {
                                idp += 7;
                                const char* ide = std::strchr(idp, '"');
                                if (ide) used.insert(std::string(idp, (size_t)(ide - idp)));
                            }
                        }
                        std::fclose(mf);
                    }
                }
                ScanModMeshes(st);
                int unused = 0;
                for (const auto& mm : st.modMeshes) {
                    if (used.count(mm.name) == 0) {
                        ConsolePrint(st, "unused mesh: " + mm.name);
                        unused++;
                    }
                }
                std::snprintf(st.statusMsg, sizeof(st.statusMsg), "%d unused mesh file(s) (see Console)", unused);
            }
        }
        ImGui::End();

        // Console (automation commands)
        ImGui::Begin("Console");
#ifdef _WIN32
        if (g_mcpListen != INVALID_SOCKET) {
            ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.0f), "MCP: listening on http://127.0.0.1:8765/mcp");
            ImGui::SameLine();
            if (ImGui::SmallButton("Stop MCP")) McpStop();
        } else {
            ImGui::TextDisabled("MCP server stopped");
            ImGui::SameLine();
            if (ImGui::SmallButton("Start MCP")) McpStart();
        }
#endif
        ImGui::BeginChild("##ConsoleLog", ImVec2(0, -28), true);
        for (const auto& l : st.consoleLog) ImGui::TextUnformatted(l.c_str());
        ImGui::EndChild();
        {
            static bool refocus = false;
            if (refocus) { ImGui::SetKeyboardFocusHere(); refocus = false; }
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##ConsoleInput", st.consoleInput, sizeof(st.consoleInput), ImGuiInputTextFlags_EnterReturnsTrue)) {
                std::string cmd = st.consoleInput;
                st.consoleInput[0] = '\0';
                ExecuteEditorCommand(st, cmd);
                refocus = true;
            }
        }
        ImGui::End();

        // Model viewer (Keklick-style bottom panel with All / Characters / Models + Folder filter)
        ImGui::Begin("Model viewer");
        ImGui::InputTextWithHint("##MVSearch", "Search characters and loaded models...", st.mvFilter, sizeof(st.mvFilter));
        auto mvTabBtn = [&](const char* lbl, int idx) {
            bool act = (st.mvTab == idx);
            if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.48f, 0.90f, 1.0f));
            if (ImGui::Button(lbl)) st.mvTab = idx;
            if (act) ImGui::PopStyleColor();
            ImGui::SameLine();
        };
        mvTabBtn("All", 0);
        mvTabBtn("Characters", 1);
        mvTabBtn("Models", 2);
        static int mvFolder = 0;
        const char* mvFolders[] = { "Every folder", "\\CHARA\\", "\\ANIM\\", "\\ITEM\\", "\\BG\\" };
        ImGui::SetNextItemWidth(130);
        ImGui::Combo("Folder", &mvFolder, mvFolders, 5);
        ImGui::Separator();

        ImGui::Columns(2, "##MVCols", true);
        ImGui::SetColumnWidth(0, 310.0f);
        ImGui::BeginChild("##MVList", ImVec2(0, 0), false);
        // 1) Characters from CHARA_FILE_INFOS (exact SH1 names + animated ILM/ANM)
        if (st.mvTab == 0 || st.mvTab == 1) {
            if (mvFolder == 0 || mvFolder == 1 || mvFolder == 2) {
                for (int ci = 0; ci < (int)(sizeof(kCharaList) / sizeof(kCharaList[0])); ++ci) {
                    const CharaDef& cd = kCharaList[ci];
                    std::string display = std::string("chara ") + cd.name;
                    if (st.mvFilter[0] && display.find(st.mvFilter) == std::string::npos) continue;
                    bool sel = (st.mvIsChara && st.mvCharaName == cd.name);
                    if (ImGui::Selectable(display.c_str(), sel)) {
                        LoadPreviewChara(st, cd);
                    }
                }
            }
        }
        // 2) Models (.PLM / .IPD)
        if (st.mvTab == 0 || st.mvTab == 2) {
            for (const auto& a : st.discAssets) {
                bool isPlm = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".PLM");
                bool isIpd = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".IPD");
                if (!isPlm && !isIpd) continue;
                if (mvFolder > 0 && a.name.rfind(mvFolders[mvFolder], 0) != 0) continue;
                std::string display = "model " + a.name;
                if (st.mvFilter[0] && display.find(st.mvFilter) == std::string::npos) continue;
                if (ImGui::Selectable(display.c_str(), !st.mvIsChara && st.mvAssetName == a.name)) {
                    LoadPreviewPlm(st, a);
                }
            }
        }
        ImGui::EndChild();
        ImGui::NextColumn();
        st.mvRect = ImVec4(0, 0, 0, 0);
        if (!st.mvAssetName.empty()) {
            ImGui::Text("%s (%zu verts, %zu tris)", st.mvAssetName.c_str(), st.mvVerts.size(), st.mvTris.size());
            ImGui::Checkbox("Lit", &st.mvLit); ImGui::SameLine();
            ImGui::Checkbox("Wireframe", &st.mvWire); ImGui::SameLine();
            if (st.mvIsChara) { ImGui::Checkbox("Skeleton", &st.mvShowSkel); ImGui::SameLine(); }
            ImGui::Checkbox("Keep turning", &st.mvSpin); ImGui::SameLine();
            if (ImGui::Button("Reset view")) { st.mvYaw = 0.5f; st.mvPitch = 0.25f; }
            ImGui::SameLine();
            if (st.mvIsChara) {
                if (!st.mvCharaAnms.empty()) {
                    ImGui::SetNextItemWidth(175);
                    if (ImGui::BeginCombo("##MVAnm", st.mvCharaAnmPath.c_str())) {
                        for (const auto& anmP : st.mvCharaAnms) {
                            if (ImGui::Selectable(anmP.c_str(), st.mvCharaAnmPath == anmP)) {
                                for (const auto& cd : kCharaList) {
                                    if (st.mvCharaName == cd.name) { LoadPreviewChara(st, cd, anmP); break; }
                                }
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                }
                if (ImGui::Button(st.mvAnimPlaying ? "Pause" : "Play")) st.mvAnimPlaying = !st.mvAnimPlaying;
                if (st.mvAnimKeyframeCount > 0) {
                    if (st.mvAnimPlaying) {
                        st.mvAnimTime += dt * st.mvAnimFps;
                        if (st.mvAnimTime >= (float)st.mvAnimKeyframeCount) st.mvAnimTime -= (float)st.mvAnimKeyframeCount;
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(110);
                    ImGui::SliderFloat("KF", &st.mvAnimTime, 0.0f, (float)std::max(0, st.mvAnimKeyframeCount - 1), "%.1f");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(70);
                    ImGui::SliderFloat("FPS", &st.mvAnimFps, 1.0f, 30.0f, "%.0f");
                    EvalCharaPose(st, false);
                }
            } else if (!st.mvSubModels.empty()) {
                ImGui::SetNextItemWidth(160);
                const char* curSub = (st.mvSelectedSubIdx >= 0 && st.mvSelectedSubIdx < (int)st.mvSubModels.size())
                    ? st.mvSubModels[st.mvSelectedSubIdx].c_str() : "All sub-models";
                if (ImGui::BeginCombo("##MVSub", curSub)) {
                    if (ImGui::Selectable("All sub-models", st.mvSelectedSubIdx == -1)) {
                        LoadPreviewPlm(st, st.mvCurrentAsset, -1);
                    }
                    for (int si = 0; si < (int)st.mvSubModels.size(); ++si) {
                        if (ImGui::Selectable(st.mvSubModels[si].c_str(), st.mvSelectedSubIdx == si)) {
                            LoadPreviewPlm(st, st.mvCurrentAsset, si);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            if (ImGui::Button("Place at Camera")) {
                PushUndo(st);
                if (st.mvIsChara) {
                    EditorObject eo;
                    eo.id = st.mvCharaName;
                    eo.kind = "spawn";
                    eo.chara = st.mvCharaName;
                    eo.pos[0] = st.camPos[0]; eo.pos[1] = 0.0f; eo.pos[2] = st.camPos[2];
                    st.objects.push_back(eo);
                } else {
                    std::string modelName = st.mvAssetName;
                    if (!st.mvSubModels.empty()) {
                        int pick = (st.mvSelectedSubIdx >= 0 && st.mvSelectedSubIdx < (int)st.mvSubModels.size()) ? st.mvSelectedSubIdx : 0;
                        modelName = st.mvSubModels[pick];
                    }
                    st.objects.push_back({modelName, "model", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {1, 1, 1}});
                }
                st.selectedIdx = (int)st.objects.size() - 1;
                st.unsaved = true;
            }
            if (st.mvSpin) st.mvYaw += dt * 0.8f;
            ImVec2 avail = ImGui::GetContentRegionAvail();
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            if (avail.x > 16.0f && avail.y > 16.0f) {
                st.mvRect = ImVec4(p0.x, p0.y, avail.x, avail.y);
                ImGui::InvisibleButton("##MVOrbit", avail);
                if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                    ImVec2 d = ImGui::GetIO().MouseDelta;
                    st.mvYaw += d.x * 0.01f;
                    st.mvPitch += d.y * 0.01f;
                }
            }
        } else {
            ImGui::TextDisabled("Pick a character or model (.PLM / .IPD) from the list.");
        }
        ImGui::Columns(1);
        ImGui::End();

        if (st.showHelp) {
            ImGui::Begin("Help (F1)", &st.showHelp);
            ImGui::Text("Navigation:");
            ImGui::BulletText("Right-click + WASD / Q / E (+ Shift fast) to fly");
            ImGui::BulletText("Left-click object to select; drag X/Y/Z gizmo");
            ImGui::Separator();
            ImGui::Text("Shortcuts:");
            ImGui::BulletText("Ctrl+S: Save editor_objects.json");
            ImGui::BulletText("Ctrl+Z / Ctrl+Y: Undo / Redo");
            ImGui::BulletText("Ctrl+D: Duplicate | Delete: Remove | F: Fly to");
            ImGui::BulletText("Ctrl+A: Select all | Esc: Select none");
            ImGui::BulletText("M / Shift+M: Mirror X / Mirror Z");
            ImGui::BulletText("Arrows / PgUp / PgDn: Nudge selected object");
            ImGui::BulletText("F1: Toggle this Help window");
            ImGui::Separator();
            ImGui::Text("Lua API (mods/<id>/scripts/main.lua):");
            ImGui::BulletText("sh.log(msg) | sh.show_message(msg)");
            ImGui::BulletText("sh.get_player_pos() | sh.set_player_pos(x,y,z)");
            ImGui::BulletText("sh.get_health() | sh.set_health(hp)");
            ImGui::BulletText("sh.is_action_pressed()");
            ImGui::BulletText("sh.get_flag(name) | sh.set_flag(name, bool)");
            ImGui::BulletText("sh.get_save_flag(id) | sh.set_save_flag(id, bool)");
            ImGui::BulletText("sh.get_objects() | sh.get_object(id) | sh.load_map(m)");
            ImGui::BulletText("sh.on_trigger(id, kind) callback");
            ImGui::End();
        }

        // 3D floating labels & orientation gizmo (Keklick-style)
        {
            ImDrawList* bg = ImGui::GetBackgroundDrawList();
            if (st.rectSelecting) {
                bg->AddRectFilled(ImVec2(st.rectStart[0], st.rectStart[1]), ImVec2(st.rectEnd[0], st.rectEnd[1]), IM_COL32(90, 160, 255, 40));
                bg->AddRect(ImVec2(st.rectStart[0], st.rectStart[1]), ImVec2(st.rectEnd[0], st.rectEnd[1]), IM_COL32(120, 180, 255, 220));
            }
            if (st.snapMarkerValid) {
                float sx, sy;
                if (ProjectWorldToScreen(st, st.snapMarker[0], st.snapMarker[1], st.snapMarker[2], winW, winH, sx, sy)) {
                    bg->AddCircle(ImVec2(sx, sy), 7.0f, IM_COL32(255, 220, 65, 255), 12, 2.0f);
                    bg->AddLine(ImVec2(sx - 10, sy), ImVec2(sx + 10, sy), IM_COL32(255, 220, 65, 200), 1.5f);
                    bg->AddLine(ImVec2(sx, sy - 10), ImVec2(sx, sy + 10), IM_COL32(255, 220, 65, 200), 1.5f);
                }
            }
            if (st.hasCursor) {
                float sx, sy;
                if (ProjectWorldToScreen(st, st.cursorPos[0], st.cursorPos[1], st.cursorPos[2], winW, winH, sx, sy)) {
                    bg->AddCircle(ImVec2(sx, sy), 6.0f, IM_COL32(255, 80, 80, 255), 12, 1.5f);
                    bg->AddLine(ImVec2(sx - 9, sy), ImVec2(sx + 9, sy), IM_COL32(255, 80, 80, 230), 1.5f);
                    bg->AddLine(ImVec2(sx, sy - 9), ImVec2(sx, sy + 9), IM_COL32(255, 80, 80, 230), 1.5f);
                }
            }
            if (st.groundProbe) {
                ImVec2 mp = ImGui::GetIO().MousePos;
                float gp[3];
                if (MouseToGround(st, mp.x, mp.y, winW, winH, gp)) {
                    float gy;
                    if (RaycastDownToMesh(st, gp[0], gp[2], st.camPos[1], gy)) {
                        float sx, sy;
                        if (ProjectWorldToScreen(st, gp[0], gy, gp[2], winW, winH, sx, sy)) {
                            bg->AddCircleFilled(ImVec2(sx, sy), 4.0f, IM_COL32(120, 255, 160, 255));
                            char gbuf[64];
                            std::snprintf(gbuf, sizeof(gbuf), "ground y=%.2f", gy);
                            bg->AddText(ImVec2(sx + 8, sy - 8), IM_COL32(160, 255, 190, 255), gbuf);
                        }
                    }
                }
            }
            for (int i = 0; i < (int)st.objects.size(); ++i) {
                const auto& obj = st.objects[i];
                if (!obj.visible) continue;
                float sx, sy;
                if (!ProjectWorldToScreen(st, obj.pos[0], obj.pos[1] + 0.6f, obj.pos[2], winW, winH, sx, sy)) continue;
                ImU32 col = IM_COL32(230, 230, 240, 255);
                if (obj.kind == "event")       col = IM_COL32(195, 130, 255, 255);
                else if (obj.kind == "door")   col = IM_COL32(255, 165, 55, 255);
                else if (obj.kind == "camera") col = IM_COL32(90, 175, 255, 255);
                else if (obj.kind == "floor")  col = IM_COL32(75, 225, 110, 255);
                else if (obj.kind == "wall")   col = IM_COL32(255, 130, 45, 255);
                std::string lbl = obj.id + " [" + obj.kind + "]";
                ImVec2 ts = ImGui::CalcTextSize(lbl.c_str());
                ImVec2 p0(sx - 8, sy - ts.y - 5), p1(sx + ts.x + 8, sy + 3);
                ImU32 borderCol = (col & 0x00FFFFFFu) | (150u << 24);
                bg->AddRectFilled(p0, p1, IM_COL32(18, 22, 28, 215), 9.0f);
                bg->AddRect(p0, p1, borderCol, 9.0f, 0, 1.2f);
                bg->AddText(ImVec2(sx, sy - ts.y - 1), col, lbl.c_str());
            }

            // Corner XYZ orientation axes (top-right of viewport)
            float axCx = (float)winW * 0.72f;
            float axCy = 98.0f;
            float axR  = 28.0f;
            auto drawAxisDot = [&](float vx, float vy, float vz, ImU32 c, const char* name) {
                float cy = std::cos(st.camYaw), sy = std::sin(st.camYaw);
                float cp = std::cos(st.camPitch), sp = std::sin(st.camPitch);
                float rx = vx * cy - vz * sy;
                float rz = vx * sy + vz * cy;
                float ry = vy * cp + rz * sp;
                ImVec2 p(axCx + rx * axR, axCy - ry * axR);
                bg->AddLine(ImVec2(axCx, axCy), p, c, 2.0f);
                bg->AddCircleFilled(p, 8.0f, c);
                bg->AddText(ImVec2(p.x - 3.5f, p.y - 6.5f), IM_COL32(15, 15, 15, 255), name);
            };
            drawAxisDot(1, 0, 0, IM_COL32(235, 75, 75, 255), "X");
            drawAxisDot(0, 1, 0, IM_COL32(95, 220, 95, 255), "Y");
            drawAxisDot(0, 0, 1, IM_COL32(80, 145, 255, 255), "Z");
            bg->AddText(ImVec2(axCx - 16.0f, axCy + axR + 10.0f), IM_COL32(210, 215, 225, 255), "Persp");
        }

        if (st.pendingSwitchKind != 0 && !ImGui::IsPopupOpen("Unsaved changes")) {
            ImGui::OpenPopup("Unsaved changes");
        }
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("You have unsaved changes on %s.", st.currentMap.c_str());
            ImGui::Separator();
            auto applyPendingSwitch = [&]() {
                if (st.pendingSwitchKind == 1) {
                    st.currentMap = st.pendingSwitchId;
                    st.pendingLoadMap = st.pendingSwitchId;
                    st.pendingLoadFrames = 2;
                } else if (st.pendingSwitchKind == 2) {
                    st.currentMod = st.pendingSwitchId;
                    LoadModObjects(st);
                    LoadLuaScript(st);
                    ScanModMeshes(st);
                    st.openModMesh = -1;
                    std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Switched to mod '%s'", st.currentMod.c_str());
                }
                st.pendingSwitchKind = 0;
                st.pendingSwitchId.clear();
            };
            if (ImGui::Button("Save", ImVec2(110, 0))) {
                SaveModObjects(st);
                ImGui::CloseCurrentPopup();
                applyPendingSwitch();
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard", ImVec2(110, 0))) {
                ImGui::CloseCurrentPopup();
                applyPendingSwitch();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(110, 0))) {
                ImGui::CloseCurrentPopup();
                st.pendingSwitchKind = 0;
                st.pendingSwitchId.clear();
            }
            ImGui::EndPopup();
        }

        // Status Bar
        ImGui::SetNextWindowPos(ImVec2(0, (float)winH - 26));
        ImGui::SetNextWindowSize(ImVec2((float)winW, 26));
        ImGui::Begin("##StatusBar", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoDocking);
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "%s", st.statusMsg);
        {
            const char* hint = "Select: click an object; drag on empty space for a rectangle";
            if (st.tool == ToolKind::ColFloor) hint = "Collision floor: click two opposite corners (Esc cancels)";
            else if (st.tool == ToolKind::ColWall) hint = "Collision wall: click two opposite corners (Esc cancels)";
            else if (st.gizmo == GizmoMode::Move) hint = "Move: drag an arrow; Shift+click adds; Ctrl+Z undo";
            else if (st.gizmo == GizmoMode::Rotate) hint = "Rotate: drag a ring";
            else if (st.gizmo == GizmoMode::Scale) hint = "Scale: drag a knob";
            ImGui::SameLine();
            ImGui::TextDisabled("| %s", hint);
        }
        ImGui::SameLine(std::max(380.0f, (float)winW - 360.0f));
        ImGui::TextDisabled("%d sel  |  Snap %.2f m  |  Cam %.1f %.1f %.1f",
                            st.selectedIdx >= 0 ? 1 : 0, st.snapStep,
                            st.camPos[0], st.camPos[1], st.camPos[2]);
        ImGui::End();

        if (!st.pendingLoadMap.empty()) {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2((float)winW, (float)winH));
            ImGui::Begin("##LoadingMapOverlay", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking);
            ImVec2 sz = ImGui::CalcTextSize(("Loading " + st.pendingLoadMap + "...").c_str());
            ImGui::SetCursorPos(ImVec2((winW - sz.x) * 0.5f, (winH - sz.y) * 0.5f));
            ImGui::Text("Loading %s...", st.pendingLoadMap.c_str());
            ImGui::End();
            if (--st.pendingLoadFrames <= 0) {
                st.currentMap = st.pendingLoadMap;
                st.pendingLoadMap.clear();
                LoadCamZonesFromSource(st);
                LoadModObjects(st);
                LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
            }
        }

        // Floating 3D labels over events, doors, spawns, and selected world object (distance-culled + anti-overlap)
        {
            ImDrawList* bg = ImGui::GetBackgroundDrawList();
            std::vector<ImVec2> placedTags;
            auto drawTag = [&](float wx, float wy, float wz, const char* txt, ImU32 col, bool force = false) {
                float dx = wx - st.camPos[0], dy = wy - st.camPos[1], dz = wz - st.camPos[2];
                if (!force && (dx*dx + dy*dy + dz*dz) > 28.0f * 28.0f) return;
                float sx, sy;
                if (!ProjectWorldToScreen(st, wx, wy, wz, winW, winH, sx, sy)) return;
                if (sx < 60 || sy < 56 || sx > (float)winW - 60 || sy > (float)winH - 40) return;
                if (!force) {
                    for (const auto& pt : placedTags) {
                        if (std::fabs(pt.x - sx) < 90.0f && std::fabs(pt.y - sy) < 15.0f) return;
                    }
                }
                placedTags.push_back(ImVec2(sx, sy));
                ImVec2 ts = ImGui::CalcTextSize(txt);
                ImVec2 p0(sx - 7, sy - 3), p1(sx + ts.x + 7, sy + ts.y + 3);
                ImU32 borderCol = (col & 0x00FFFFFFu) | (125u << 24);
                bg->AddRectFilled(p0, p1, IM_COL32(16, 19, 25, 210), 8.0f);
                bg->AddRect(p0, p1, borderCol, 8.0f, 0, 1.0f);
                bg->AddText(ImVec2(sx, sy), col, txt);
            };
            for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
                const auto& ev = st.mapEvents[ei];
                if (!ev.hasPos) continue;
                bool isDoor = (ev.kind == "door");
                if (isDoor && !st.showDoors) continue;
                if (!isDoor && !st.showEvents) continue;
                ImU32 col = isDoor ? IM_COL32(255, 160, 55, 255)
                          : (ev.kind == "fmv" ? IM_COL32(255, 225, 85, 255)
                          : (ev.kind == "item" ? IM_COL32(220, 125, 255, 255)
                          : IM_COL32(115, 215, 255, 255)));
                drawTag(ev.x, ev.y + (isDoor ? 1.9f : 1.2f), ev.z, ev.label.c_str(), col, ei == st.selectedEventIdx);
            }
            if (st.showMapPoints) {
                for (int pi = 0; pi < (int)st.mapPoints.size(); ++pi) {
                    const auto& mp = st.mapPoints[pi];
                    std::string lbl = "point " + std::to_string(mp.idx);
                    drawTag(mp.x, 1.15f, mp.z, lbl.c_str(), IM_COL32(105, 225, 255, 255), pi == st.selectedPointIdx);
                }
            }
            if (st.showSpawns) {
                for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
                    const auto& sp = st.mapSpawns[si];
                    std::string lbl = sp.chara + " [" + std::to_string(sp.group) + ":" + std::to_string(sp.slot) + "] " + sp.difficulty;
                    drawTag(sp.x, 1.5f, sp.z, lbl.c_str(), IM_COL32(255, 130, 200, 255), si == st.selectedSpawnIdx);
                }
            }
            if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
                const auto& wi = st.worldInstances[st.selectedWorldIdx];
                drawTag((wi.minB[0] + wi.maxB[0]) * 0.5f, wi.maxB[1] + 0.3f, (wi.minB[2] + wi.maxB[2]) * 0.5f,
                        wi.name.c_str(), IM_COL32(170, 235, 255, 255), true);
            }
        }

        st.weatherTime += dt;
        ImGui::Render();

        glViewport(0, 0, winW, winH);
        glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (const auto& o : st.objects) {
            if ((o.kind == "model" || o.kind == "mesh") && !o.id.empty()) EnsureModelMeshCached(st, o.id);
            if (o.kind == "pickup") {
                const char* pm = PickupWorldModelName(o.item);
                if (pm) EnsureModelMeshCached(st, pm);
            }
        }
        Draw3DGridAndScene(st, 0, 0, winW, winH);

        ImGui_GL_RenderDrawData(ImGui::GetDrawData());
        DrawModelViewer3D(st, winW, winH);
        DrawCamZonePiP(st, winW, winH);
        if (st.screenshotPath[0] != '\0') {
            std::vector<u8> px((size_t)winW * (size_t)winH * 4);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, winW, winH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            std::vector<u32> rgba((size_t)winW * (size_t)winH);
            for (int y = 0; y < winH; ++y) {
                const u8* row = px.data() + (size_t)(winH - 1 - y) * (size_t)winW * 4;
                for (int x = 0; x < winW; ++x) {
                    rgba[(size_t)y * (size_t)winW + (size_t)x] = (u32)row[x * 4 + 0] |
                        ((u32)row[x * 4 + 1] << 8) | ((u32)row[x * 4 + 2] << 16) | ((u32)row[x * 4 + 3] << 24);
                }
            }
            std::error_code sec;
            fs::create_directories(fs::path(st.screenshotPath).parent_path(), sec);
            WriteTgaRGBA(st.screenshotPath, winW, winH, rgba);
            ConsolePrint(st, std::string("screenshot: ") + st.screenshotPath);
            st.screenshotPath[0] = '\0';
        }
        SDL_GL_SwapWindow(window);
    }

    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
#endif
