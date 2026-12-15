// Phase 0 tech spike: a generated cave, lava light, flowing water, measured
// against the 120 fps budget. See docs/phase0.md.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "breath.h"
#include "camera.h"
#include "crash_report.h"
#include "engine.h"
#include "frame_timer.h"
#include "creatures.h"
#include "ecology.h"
#include "physics.h"
#include "gpu.h"
#include "loading_screen.h"
#include "editor/editor_app.h"
#include "profile.h"
#include "swapchain.h"
#include "soundscape.h"
#include "tools.h"

namespace {

// A scripted tool action for headless tests, at a given frame.
struct ScriptEvent {
    enum Kind { Dig, Charge, Detonate, Use, Beacon, BigCharge, Grazer, Stalker, Scrape } kind;
    int tool = 0;         // Use: 0 pickaxe, 1 drill, 2 charge, 3 beacon, 4 big charge, 5 scraper
    int holdFrames = 1;   // Use: frames to hold the button
    int frame = 0;
    float position[3] = {};  // metres
    float radius = 0.5f;     // metres (dig only)
};

struct Options {
    bool headless = false;
    bool validation = false;
    bool trace = false;  // headless: one line per frame (hang hunting)
    bool vsync = false;
    int frames = 120;
    std::string screenshot;
    float voxelCm = 20.0f;
    float extentM = 128.0f;
    float heightM = 64.0f;
    bool heightGiven = false;
    int world = 0;  // 0: the endless caves; 1: the first map, the jungle sinkhole
    int streamChunks = 10;
    std::string saveFile = "world.fvesave";  // F5 saves here, F9 loads
    std::string loadPath;                    // load this world at start
    std::string savePath;                    // headless: save the world at the end
    // Headless: camera path, frame -> position in metres (linear in between).
    std::vector<std::array<float, 4>> waypoints;
    std::vector<int> pings;   // headless: sonar pulses at these frames
    bool startDriving = false;  // headless: start in the drill vehicle
    bool startWalking = false;  // headless: start on foot
    // Headless: held controls, frames [F, F+N): throttle/forward, steer/strafe, drill/jump, drill pitch (deg/s).
    std::vector<std::array<float, 6>> inputs;
    bool mapView = false;     // headless: draw the sonar map
    float mapAngles[4] = {35.0f, -40.0f, 60.0f, 6.0f};  // yaw, pitch (degrees), distance, cut above (metres)
    uint32_t width = 0;   // 0: 1600x900 window, 2560x1440 headless
    uint32_t height = 0;
    float renderScale = 1.0f;
    int lightIterations = 8;
    int lightConverge = 768;
    int springBudget = 12000;
    bool listSources = false;
    bool waterStats = false;
    bool plantStats = false;
    int findMaterial = -1;  // --find-material: list where it is (with --plant-stats)
    float lungsAt[2] = {-1.0f, -1.0f};  // --lungs LOAD,HEALTH: start with spores already breathed in (tests)
    int plantSpeed = 1;
    bool noFog = false;
    bool noXray = false;
    bool classic = false;  // old lighting: no horror darkness or dust
    bool noDust = false, noMotes = false;
    bool abB = false;  // draw with the march's A/B variant B (--ab b)
    bool prepass = false;  // --prepass: start rays where the march prepass says (off by default: slower on the 3070)
    bool noBounce = false;   // no bounce light (for comparing)
    float lightWindowM = 76.8f;
    float microM = 12.0f;    // micro-voxel radius in metres, 0 disables
    float sonarRangeM = 40.0f;
    float sonarM = 0.0f;     // headless: freeze a sonar pulse at this radius (metres)
    bool hasCamera = false;
    float camera[5] = {};  // x, y, z (metres), yaw, pitch (degrees)
    // Headless: more views of the final state, saved next to --screenshot.
    std::vector<std::array<float, 5>> extraCameras;
    std::vector<ScriptEvent> script;
    std::vector<int> snapFrames;  // headless: also save these frames
    int snapEvery = 0;            // headless: also save every Nth frame
    // Headless: circle around (x, z) at radius r and height y, facing the
    // middle, one turn every `period` frames from frame `from` (the loading
    // screen's flyover; see tools/make_loading_video.sh).
    bool orbit = false;
    float orbitArgs[6] = {};  // x, z, radius, y, period frames, start frame
    std::string audioWav;         // headless: write the sound to this .wav
    std::string loadingShot;      // headless: save loading screen frames while the engine starts
    bool mute = false;
    std::string speakers = "auto";  // auto, stereo or 5.1
    // Voxel models to place: path, and where (metres) and facing (degrees) if given.
    struct ModelSpawn {
        std::string path;
        bool placed = false;
        float at[4] = {};  // x, y, z, yaw
    };
    std::vector<ModelSpawn> models;
    bool creatures = false;      // place the bundled test models in front of the camera
    bool ecology = true;         // grazers and the stalker (--no-ecology: none)
    float ecoSpeed = 1.0f;       // --eco-speed: the creatures' timers run this much faster (tests)
    bool ecoStats = false;       // headless: print the ecology every second
    bool editor = false;         // the asset editor instead of the game
    std::string editPath;        // editor: a model to open
    std::string editorTestDir;   // headless editor self-test output
    std::string modelCheck;      // load a model, print it, check the .fvm round trip, exit
    std::string modelSave;       // with --model-check: also save it as .fvm here
};

void printUsage() {
    std::printf(
        "Usage: fve [options]\n"
        "  --voxel-cm N        voxel size in centimetres (default 20)\n"
        "  --extent-m N        size across of the window of the world kept on the GPU, in metres (default 128);\n"
        "                      the world itself goes on in every direction and the window follows the camera\n"
        "  --height-m N        window height in metres (default 64; 128 in the sinkhole)\n"
        "  --world NAME        caves (default: endless generated caves) or sinkhole (the first map: a jungle\n"
        "                      sinkhole 260 m deep, dig down through water, dry caves and lava)\n"
        "  --stream-chunks N   32^3-voxel chunks generated per frame as the window moves (default 10)\n"
        "  --save-file PATH    where F5 saves the world and F9 loads it from (default world.fvesave)\n"
        "  --load PATH         start from a saved world\n"
        "  --save PATH         headless: save the world at the end\n"
        "  --ping F            headless: send a sonar pulse from the camera at frame F (repeatable)\n"
        "  --map yaw,pitch,distance,cut   headless: draw the sonar map instead of the view (degrees, metres;\n"
        "                      cut: leave out what is higher than this above the camera)\n"
        "  --walk              headless: start on foot (the camera is the player's eyes)\n"
        "  --drive             headless: start in the drill vehicle, placed where the camera is\n"
        "  --input F:N:a,b,c,d headless: hold controls for N frames from frame F; driving: throttle, steer,\n"
        "                      drill (0/1), drill aim (degrees per second); on foot: forward, strafe, jump (0/1)\n"
        "  --waypoint F:x,y,z  headless: be at x,y,z metres at frame F, moving in a straight line between\n"
        "                      waypoints (repeatable); the camera keeps its --camera angles\n"
        "  --width N --height N   window size (default 1600x900) or headless size (default 2560x1440)\n"
        "  --render-scale F    internal resolution scale, e.g. 0.5 (default 1.0)\n"
        "  --light-iters N     light propagation steps per frame while converging (default 8)\n"
        "  --light-converge N  light steps after a change before light stops updating (default 768)\n"
        "  --spring-budget N   springs and vents pause while more liquid bricks than this are awake (default 12000)\n"
        "  --light-window-m N  size of the light update cube around the camera while flows change light (default 77)\n"
        "  --vsync             cap to display refresh (default uncapped)\n"
        "  --validation        enable Vulkan validation layers\n"
        "  --trace             headless: print one line per frame (to find where a run stops)\n"
        "  --headless          render offscreen, no window\n"
        "  --list-sources      headless: print where water inlets, seeps and vents are, in metres\n"
        "  --water-stats       headless: at the end, print how much water there is and how much stands in pools\n"
        "  --plant-stats       headless: at the end, count the plant voxels (moss, fungi, vines, dead vines)\n"
        "  --plant-speed N     plant growth steps per flow tick (default 1; 0 stops plants; more for tests)\n"
        "  --lungs L,H         start with spore load L and health H (0..1), to see the effect on screen\n"
        "  --frames N          frames to run in headless mode (default 120)\n"
        "  --screenshot PATH   save the last headless frame as a .ppm\n"
        "  --camera x,y,z,yaw,pitch   start position in metres and angles in degrees\n"
        "  --also-camera x,y,z,yaw,pitch   headless: also save the final state from here (repeatable;\n"
        "                      files are the --screenshot name plus _1, _2, ...)\n"
        "  --micro-m N         radius in metres of real sub-voxel geometry; 0 shades it only (default 12)\n"
        "  --sonar-range-m N   sonar reach in metres (default 40)\n"
        "  --sonar-m N         headless: show a sonar pulse frozen at radius N metres from the camera\n"
        "  --no-fog            do not draw gas (G toggles it in the window)\n"
        "  --no-xray           the sonar wave does not show what is behind the rock\n"
        "  --classic           the old lighting: lava glow carries far, no dust in the air (F3 toggles)\n"
        "  --no-dust, --no-motes   horror lighting without the dust in the air or the motes (for measuring)\n"
        "  --ab a|b            draw with the ray march's A/B variant (default a; b: without traced shadows; F4 flips)\n"
        "  --prepass               march prepass on (same image; off by default, slower on the RTX 3070; F6 toggles)\n"
        "  --no-bounce             no bounce light: lava, beacons and sky light only what the light volume reaches (F8 toggles)\n"
        "  --dig F:x,y,z[,r]   headless: dig a hole of radius r metres (default 0.5) at frame F (repeatable)\n"
        "  --charge F:x,y,z    headless: place a charge at frame F (repeatable)\n"
        "  --find-material N  with --plant-stats: print where (every 97th voxel of) material N is\n"
        "  --bigcharge F:x,y,z headless: place a big plastic charge at frame F (repeatable)\n"
        "  --beacon F:x,y,z    headless: place a blue light beacon standing up from x,y,z at frame F (repeatable)\n"
        "  --snap F            headless: also save frame F, named after --screenshot plus _fF (repeatable)\n"
        "  --snap-every N      headless: also save every Nth frame (for making videos)\n"
        "  --orbit x,z,r,y,period[,start]   headless: circle (x, z) at radius r and height y metres, facing\n"
        "                      the middle (pitch from --camera), one turn every `period` frames from frame `start`\n"
        "  --audio-wav PATH    headless: render the sound (30 frames per second) into a .wav\n"
        "  --loading-shot PATH headless: save the loading screen as the engine starts (PATH plus _1, _2, ...)\n"
        "  --mute              start with the sound off (F2 toggles it in the window)\n"
        "  --speakers S        auto, stereo or 5.1 (default auto: 5.1 when the sound device has 6 or more\n"
        "                      channels; headless: stereo unless 5.1 is asked for, the .wav gets 6 channels)\n"
        "  --use F:tool[,N]    headless: at frame F aim at the crosshair and use pickaxe, drill, charge, beacon, bigcharge or scraper,\n"
        "                      holding the button for N frames (default 1)\n"
        "  --detonate F        headless: set off every placed charge at frame F (repeatable)\n"
        "  --model PATH[@x,y,z[,yaw]]   place a voxel model (.vox from MagicaVoxel, or .fvm) at x,y,z metres\n"
        "                      facing yaw degrees; without a place, in front of the camera (repeatable)\n"
        "  --creatures         place the test models (miner, hound, glowing fungus) in front of the camera\n"
        "  --no-ecology        no cave creatures (grazers on the beacon moss, the stalker)\n"
        "  --eco-speed N       the cave creatures' timers (arrivals, bites, breeding) run N times faster\n"
        "  --eco-stats         headless: print the cave creatures every second\n"
        "  --grazer F:x,y,z    headless: a grazer at x,y,z (feet, metres) at frame F (repeatable)\n"
        "  --stalker F:x,y,z   headless: the stalker at x,y,z at frame F, hunting at once (repeatable)\n"
        "  --scrape F:x,y,z    headless: scrape plants off round x,y,z at frame F (repeatable)\n"
        "  --model-check PATH  load a model, print its parts and bones, check it saves and loads as .fvm, exit\n"
        "  --model-save PATH   with --model-check: also save the model as .fvm\n"
        "  --editor            open the asset editor (templates, painting, palette, bones, poses); models are\n"
        "                      saved in my-models next to the exe and K places them in the game.\n"
        "                      With --headless: the editor's self-test, screenshots into --editor-test DIR\n"
        "  --edit PATH         open the asset editor with this model (.fvm or .vox)\n"
        "  --editor-test DIR   headless editor self-test: where its screenshots and test model go\n"
        "Controls: WASD move, mouse look, Space/C up/down, Shift fast, L lamp, Q sonar pulse, F5 save, F9 load,\n"
        "          N sonar map (mouse turns it, wheel zooms, [ and ] move the cut height), F6 march prepass on/off (default off), F8 bounce light on/off,\n"
        "          F fly / walk, E get in or out of the drill vehicle, V bring the vehicle to you,\n"
        "          K place a test model (miner, hound, fungus, then your own from the editor, in turn) in front of you\n"
        "Vehicle:  W/S drive, A/D turn, hold left mouse to drill, mouse up/down aims the drill, mouse left/right\n"
        "          turns the view\n"
        "          M micro-voxels on/off, G gas fog on/off, F3 horror lighting on/off, F4 A/B shader variant, Tab release mouse, F1 stats overlay, F11 fullscreen, Esc quit\n"
        "Tools:    1 pickaxe, 2 drill, 3 charges, 4 light beacon; left mouse uses the tool (hold to keep swinging or drilling,\n"
        "          click to place a charge or beacon); right mouse or X sets off every charge;\n"
        "          beacons glow blue and show on the sonar map, the pickaxe knocks them down\n");
}

// Parses "x,y,z,yaw,pitch" without sscanf (MSVC flags it as unsafe).
bool parseCamera(const std::string& value, float out[5]) {
    int count = 0;
    size_t pos = 0;
    while (count < 5 && pos <= value.size()) {
        const size_t comma = value.find(',', pos);
        out[count++] = float(std::atof(value.substr(pos, comma - pos).c_str()));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return count == 5;
}

// Parses "F:x,y,z[,r]".
bool parseScript(const std::string& value, ScriptEvent::Kind kind, ScriptEvent& out) {
    const size_t colon = value.find(':');
    if (colon == std::string::npos) return false;
    out.kind = kind;
    out.frame = std::atoi(value.substr(0, colon).c_str());
    float v[4] = {0.0f, 0.0f, 0.0f, out.radius};
    int count = 0;
    size_t pos = colon + 1;
    while (count < 4 && pos <= value.size()) {
        const size_t comma = value.find(',', pos);
        v[count++] = float(std::atof(value.substr(pos, comma - pos).c_str()));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    for (int i = 0; i < 3; ++i) out.position[i] = v[i];
    out.radius = v[3];
    return count >= 3;
}

Options parseOptions(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Missing value for %s\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--headless") o.headless = true;
        else if (a == "--list-sources") o.listSources = true;
        else if (a == "--water-stats") o.waterStats = true;
        else if (a == "--plant-stats") o.plantStats = true;
        else if (a == "--lungs") std::sscanf(next(), "%f,%f", &o.lungsAt[0], &o.lungsAt[1]);
        else if (a == "--find-material") o.findMaterial = std::atoi(next());
        else if (a == "--plant-speed") o.plantSpeed = std::max(0, std::atoi(next()));
        else if (a == "--no-fog") o.noFog = true;
        else if (a == "--no-xray") o.noXray = true;
        else if (a == "--classic") o.classic = true;
        else if (a == "--no-dust") o.noDust = true;
        else if (a == "--no-motes") o.noMotes = true;
        else if (a == "--ab") o.abB = std::string(next()) == "b";
        else if (a == "--prepass") o.prepass = true;
        else if (a == "--no-prepass") o.prepass = false;
        else if (a == "--no-bounce") o.noBounce = true;
        else if (a == "--mute") o.mute = true;
        else if (a == "--speakers") o.speakers = next();
        else if (a == "--audio-wav") o.audioWav = next();
        else if (a == "--loading-shot") o.loadingShot = next();
        else if (a == "--snap-every") o.snapEvery = std::atoi(next());
        else if (a == "--orbit") {
            // parseCamera reads five values; the sixth (start frame) is optional.
            const std::string v = next();
            float first[5] = {};
            const size_t last = v.rfind(',');
            int commas = int(std::count(v.begin(), v.end(), ','));
            if (!parseCamera(commas >= 5 ? v.substr(0, last) : v, first)) {
                std::fprintf(stderr, "Bad value for --orbit (want x,z,radius,y,period[,start])\n");
                std::exit(2);
            }
            for (int i = 0; i < 5; ++i) o.orbitArgs[i] = first[i];
            o.orbitArgs[5] = commas >= 5 ? float(std::atof(v.substr(last + 1).c_str())) : 0.0f;
            o.orbit = true;
        }
        else if (a == "--validation") o.validation = true;
        else if (a == "--trace") o.trace = true;
        else if (a == "--vsync") o.vsync = true;
        else if (a == "--frames") o.frames = std::atoi(next());
        else if (a == "--screenshot") o.screenshot = next();
        else if (a == "--voxel-cm") o.voxelCm = float(std::atof(next()));
        else if (a == "--extent-m") o.extentM = float(std::atof(next()));
        else if (a == "--height-m") {
            o.heightM = float(std::atof(next()));
            o.heightGiven = true;
        } else if (a == "--world") {
            const std::string w = next();
            if (w == "sinkhole") o.world = 1;
            else if (w == "caves") o.world = 0;
            else {
                std::fprintf(stderr, "Unknown world %s (want caves or sinkhole)\n", w.c_str());
                std::exit(2);
            }
        }
        else if (a == "--stream-chunks") o.streamChunks = std::atoi(next());
        else if (a == "--save-file") o.saveFile = next();
        else if (a == "--load") o.loadPath = next();
        else if (a == "--ping") o.pings.push_back(std::atoi(next()));
        else if (a == "--drive") o.startDriving = true;
        else if (a == "--walk") o.startWalking = true;
        else if (a == "--input") {
            const std::string v = next();
            const size_t c1 = v.find(':'), c2 = v.find(':', c1 + 1);
            if (c1 == std::string::npos || c2 == std::string::npos) {
                std::fprintf(stderr, "Bad value for --input (want F:N:a,b,c,d)\n");
                std::exit(2);
            }
            std::array<float, 6> in{float(std::atoi(v.substr(0, c1).c_str())),
                                    float(std::atoi(v.substr(c1 + 1, c2 - c1 - 1).c_str())), 0, 0, 0, 0};
            float vals[5] = {};
            parseCamera(v.substr(c2 + 1) + ",0,0,0,0", vals);
            for (int i = 0; i < 4; ++i) in[2 + i] = vals[i];
            o.inputs.push_back(in);
        }
        else if (a == "--map") {
            float v[5] = {};
            const std::string value = std::string(next()) + ",0";
            if (!parseCamera(value, v)) {
                std::fprintf(stderr, "Bad value for --map (want yaw,pitch,distance,cut)\n");
                std::exit(2);
            }
            o.mapView = true;
            for (int i = 0; i < 4; ++i) o.mapAngles[i] = v[i];
        }
        else if (a == "--save") o.savePath = next();
        else if (a == "--waypoint") {
            ScriptEvent ev;
            if (!parseScript(next(), ScriptEvent::Dig, ev)) {
                std::fprintf(stderr, "Bad value for --waypoint (want F:x,y,z)\n");
                std::exit(2);
            }
            o.waypoints.push_back({float(ev.frame), ev.position[0], ev.position[1], ev.position[2]});
        }
        else if (a == "--width") o.width = uint32_t(std::atoi(next()));
        else if (a == "--height") o.height = uint32_t(std::atoi(next()));
        else if (a == "--render-scale") o.renderScale = float(std::atof(next()));
        else if (a == "--light-iters") o.lightIterations = std::atoi(next());
        else if (a == "--light-converge") o.lightConverge = std::atoi(next());
        else if (a == "--spring-budget") o.springBudget = std::atoi(next());
        else if (a == "--light-window-m") o.lightWindowM = float(std::atof(next()));
        else if (a == "--micro-m") o.microM = float(std::atof(next()));
        else if (a == "--sonar-range-m") o.sonarRangeM = float(std::atof(next()));
        else if (a == "--sonar-m") o.sonarM = float(std::atof(next()));
        else if (a == "--camera") {
            o.hasCamera = parseCamera(next(), o.camera);
        } else if (a == "--also-camera") {
            std::array<float, 5> c{};
            if (parseCamera(next(), c.data())) o.extraCameras.push_back(c);
        } else if (a == "--dig" || a == "--charge" || a == "--beacon" || a == "--bigcharge" || a == "--grazer" ||
                   a == "--stalker" || a == "--scrape") {
            ScriptEvent ev;
            const ScriptEvent::Kind kind = a == "--dig"         ? ScriptEvent::Dig
                                           : a == "--charge"    ? ScriptEvent::Charge
                                           : a == "--bigcharge" ? ScriptEvent::BigCharge
                                           : a == "--grazer"    ? ScriptEvent::Grazer
                                           : a == "--stalker"   ? ScriptEvent::Stalker
                                           : a == "--scrape"    ? ScriptEvent::Scrape
                                                                : ScriptEvent::Beacon;
            if (!parseScript(next(), kind, ev)) {
                std::fprintf(stderr, "Bad value for %s (want F:x,y,z)\n", a.c_str());
                std::exit(2);
            }
            o.script.push_back(ev);
        } else if (a == "--snap") {
            o.snapFrames.push_back(std::atoi(next()));
        } else if (a == "--use") {
            const std::string v = next();
            const size_t colon = v.find(':');
            ScriptEvent ev;
            ev.kind = ScriptEvent::Use;
            ev.frame = std::atoi(v.substr(0, colon).c_str());
            std::string rest = colon == std::string::npos ? "" : v.substr(colon + 1);
            const size_t comma = rest.find(',');
            const std::string name = rest.substr(0, comma);
            ev.tool = name == "drill" ? 1 : (name == "charge" ? 2 : (name == "beacon" ? 3 : (name == "bigcharge" ? 4 : (name == "scraper" ? 5 : 0))));
            if (comma != std::string::npos) ev.holdFrames = std::max(1, std::atoi(rest.substr(comma + 1).c_str()));
            o.script.push_back(ev);
        } else if (a == "--detonate") {
            ScriptEvent ev;
            ev.kind = ScriptEvent::Detonate;
            ev.frame = std::atoi(next());
            o.script.push_back(ev);
        } else if (a == "--model") {
            Options::ModelSpawn m;
            std::string v = next();
            const size_t at = v.rfind('@');
            if (at != std::string::npos) {
                float c[5] = {0, 0, 0, 0, 0};
                std::string place = v.substr(at + 1);
                const int commas = int(std::count(place.begin(), place.end(), ','));
                if (commas == 2) place += ",0";
                place += ",0";
                if (!parseCamera(place, c)) {
                    std::fprintf(stderr, "--model: expected PATH@x,y,z[,yaw]\n");
                    std::exit(2);
                }
                m.placed = true;
                for (int k = 0; k < 4; ++k) m.at[k] = c[k];
                v = v.substr(0, at);
            }
            m.path = v;
            o.models.push_back(m);
        } else if (a == "--editor") {
            o.editor = true;
        } else if (a == "--edit") {
            o.editor = true;
            o.editPath = next();
        } else if (a == "--editor-test") {
            o.editor = true;
            o.editorTestDir = next();
        } else if (a == "--creatures") {
            o.creatures = true;
        } else if (a == "--no-ecology") {
            o.ecology = false;
        } else if (a == "--eco-speed") {
            o.ecoSpeed = std::max(0.01f, float(std::atof(next())));
        } else if (a == "--eco-stats") {
            o.ecoStats = true;
        } else if (a == "--model-check") {
            o.modelCheck = next();
        } else if (a == "--model-save") {
            o.modelSave = next();
        } else if (a == "--help" || a == "-h") {
            printUsage();
            std::exit(0);
        } else {
            std::fprintf(stderr, "Unknown option %s\n", a.c_str());
            printUsage();
            std::exit(2);
        }
    }
    if (o.width == 0 || o.height == 0) {
        // The editor's self-test: 1600x900 (its panels are sized for a screen).
        o.width = o.headless && !o.editor ? 2560 : 1600;
        o.height = o.headless && !o.editor ? 1440 : 900;
    }
    return o;
}

// Render effects that are not part of the camera, all in metres.
struct ViewEffects {
    bool lamp = true;
    float microM = 12.0f;
    float sonarOrigin[3] = {};
    float sonarRadius = 0.0f;  // <= 0: no pulse
    float sonarRange = 40.0f;
    bool gasFog = true;
    bool sonarXray = true;
    bool horror = true;  // dark caves, dust in the beams (F3)
    bool noDust = false, noMotes = false;
    bool abB = false;  // the march's A/B variant B (F4)
    bool prepass = false;  // F6
    bool bounce = true;   // F8: bounce light
};

// Sonar pulse: the shell grows at kSonarSpeed until it is 1.4x its range,
// by which point the thermal view has faded out (see march.comp).
constexpr float kSonarSpeed = 30.0f;  // metres per second

Soundscape::Listener listenerOf(const FlyCamera& cam) {
    Soundscape::Listener l{};
    l.position[0] = cam.x;
    l.position[1] = cam.y;
    l.position[2] = cam.z;
    cam.basis(l.forward, l.right, l.up);
    return l;
}

// The player: flying (no collision, for looking around and tests), on foot,
// or driving the drill vehicle. The camera follows whichever it is.
struct Avatar {
    enum class Mode { Fly, Walk, Drive } mode = Mode::Fly;
    Body player;
    Vehicle vehicle;
    bool vehiclePlaced = false;
    float viewYaw = 0.0f;  // driving: the camera's turn around the vehicle
    static constexpr float kEye = 1.65f;
    // On foot the eyes follow the feet's height through a critically damped
    // spring: stepping up or down a 20 cm voxel glides instead of snapping
    // (it never overshoots). eyeY < -1e8 means "start at the target".
    static constexpr float kEyeSmoothTime = 0.12f;  // seconds, about the time to close most of a step
    static constexpr float kEyeMaxLag = 0.45f;      // metres: falls and jumps are followed closely
    float eyeY = -1e9f, eyeVel = 0.0f;

    void startWalking(const FlyCamera& cam) {
        mode = Mode::Walk;
        eyeY = -1e9f;
        player.pos[0] = cam.x;
        player.pos[1] = cam.y - kEye;
        player.pos[2] = cam.z;
        for (float& v : player.vel) v = 0.0f;
    }
    // Puts the vehicle a few metres ahead of the camera, at foot height.
    void bringVehicle(const FlyCamera& cam, float ahead) {
        vehicle.body.pos[0] = cam.x + std::sin(cam.yaw) * ahead;
        vehicle.body.pos[1] = cam.y - kEye;
        vehicle.body.pos[2] = cam.z + std::cos(cam.yaw) * ahead;
        for (float& v : vehicle.body.vel) v = 0.0f;
        vehicle.speed = 0.0f;
        vehicle.yaw = cam.yaw;
        vehiclePlaced = true;
    }
    // Like bringVehicle, but no further than the open floor ahead allows.
    void bringVehicleClear(const FlyCamera& cam, const Nearby& world, float vs, float ahead) {
        const float eye[3] = {cam.x, cam.y - 0.6f, cam.z};
        const float dir[3] = {std::sin(cam.yaw), 0.0f, std::cos(cam.yaw)};
        bringVehicle(cam, std::clamp(clearDistance(world, vs, eye, dir, ahead + 1.5f) - 1.5f, 0.0f, ahead));
    }
    float vehicleDistance(const FlyCamera& cam) const {
        return std::hypot(vehicle.body.pos[0] - cam.x, vehicle.body.pos[2] - cam.z) +
               std::max(0.0f, std::abs(vehicle.body.pos[1] + 1.0f - cam.y) - 1.5f);
    }
    void enterVehicle() {
        mode = Mode::Drive;
        viewYaw = 0.0f;
    }
    // Out on the vehicle's left, or on top if the left is rock.
    void exitVehicle(const Nearby& world, float vs) {
        mode = Mode::Walk;
        eyeY = -1e9f;
        const float sy = std::sin(vehicle.yaw), cy = std::cos(vehicle.yaw);
        player.pos[0] = vehicle.body.pos[0] - cy * 1.6f;
        player.pos[1] = vehicle.body.pos[1];
        player.pos[2] = vehicle.body.pos[2] + sy * 1.6f;
        const float eye[3] = {vehicle.body.pos[0], vehicle.body.pos[1] + 1.0f, vehicle.body.pos[2]};
        const float left[3] = {-cy, 0.0f, sy};
        if (clearDistance(world, vs, eye, left, 1.9f) < 1.5f) {
            player.pos[0] = vehicle.body.pos[0];
            player.pos[1] = vehicle.body.pos[1] + vehicle.body.height + 0.05f;
            player.pos[2] = vehicle.body.pos[2];
        }
        for (float& v : player.vel) v = 0.0f;
    }
    // World voxel the collision readback should be centred on.
    void nearbyCentre(const FlyCamera& cam, float vs, float out[3]) const {
        const float* p = mode == Mode::Drive ? vehicle.body.pos : (mode == Mode::Walk ? player.pos : nullptr);
        out[0] = (p ? p[0] : cam.x) / vs;
        out[1] = (p ? p[1] + 1.0f : cam.y) / vs;
        out[2] = (p ? p[2] : cam.z) / vs;
    }
    // Moves the camera to the player's eyes, or behind the vehicle.
    void placeCamera(FlyCamera& cam, const Nearby& world, float vs, float dt) {
        if (mode == Mode::Walk) {
            const float target = player.pos[1] + kEye;
            if (eyeY < -1e8f) {
                eyeY = target;
                eyeVel = 0.0f;
            } else {
                // Exact step of a critically damped spring (Game Programming Gems 4, 1.10).
                const float omega = 2.0f / kEyeSmoothTime;
                const float x = omega * dt;
                const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
                const float change = eyeY - target;
                const float temp = (eyeVel + omega * change) * dt;
                eyeVel = (eyeVel - omega * temp) * decay;
                eyeY = target + (change + temp) * decay;
                if (std::abs(eyeY - target) > kEyeMaxLag) {
                    eyeY = target + std::copysign(kEyeMaxLag, eyeY - target);
                    eyeVel = 0.0f;
                }
            }
            cam.x = player.pos[0];
            cam.y = eyeY;
            cam.z = player.pos[2];
        } else if (mode == Mode::Drive) {
            const float yaw = vehicle.yaw + viewYaw;
            const float pitch = -0.12f;  // low enough to stay under a drilled tunnel's roof
            const float back[3] = {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
            const float pivot[3] = {vehicle.body.pos[0], vehicle.body.pos[1] + 1.9f, vehicle.body.pos[2]};
            const float d = clearDistance(world, vs, pivot, back, 5.5f);
            cam.x = pivot[0] + back[0] * d;
            cam.y = pivot[1] + back[1] * d;
            cam.z = pivot[2] + back[2] * d;
            cam.yaw = yaw;
            cam.pitch = pitch;
        }
    }
    // The helmet lamp lags a little behind the view, so its beam sways as you
    // turn. Unit vector, world space.
    float lampDir[3] = {0.0f, 0.0f, 1.0f};
    bool lampAimed = false;

    // Spot lights for the engine: the helmet lamp (on foot or flying, when on)
    // and the vehicle's two headlights (whenever it is out). snap: aim the
    // lamp straight at the view (no sway), for a cut to another camera.
    std::vector<SpotLight> spots(const FlyCamera& cam, float vs, bool lamp, float dt, bool snap) {
        std::vector<SpotLight> out;
        float f[3], r[3], u[3];
        cam.basis(f, r, u);
        const float k = (snap || !lampAimed) ? 1.0f : 1.0f - std::exp(-dt * 14.0f);
        float len = 0.0f;
        for (int i = 0; i < 3; ++i) {
            lampDir[i] += (f[i] - lampDir[i]) * k;
            len += lampDir[i] * lampDir[i];
        }
        len = std::sqrt(std::max(len, 1e-8f));
        for (float& c : lampDir) c /= len;
        lampAimed = true;
        if (lamp && mode != Mode::Drive) {
            // On the helmet: a hand above the eyes and a little to the right,
            // so the shadows it casts peek out from behind what they belong to.
            SpotLight l{};
            for (int i = 0; i < 3; ++i) {
                l.position[i] = ((i == 0 ? cam.x : (i == 1 ? cam.y : cam.z)) + u[i] * 0.14f + r[i] * 0.10f) / vs;
                l.direction[i] = lampDir[i];
            }
            l.colour[0] = 2.3f, l.colour[1] = 2.2f, l.colour[2] = 2.0f;
            l.range = 32.0f / vs;
            l.outerAngle = 0.46f;  // ~26 degrees
            l.innerAngle = 0.17f;
            out.push_back(l);
        }
        if (vehiclePlaced) {
            const float sy = std::sin(vehicle.yaw), cy = std::cos(vehicle.yaw);
            const float fwd[3] = {sy, 0.0f, cy}, right[3] = {cy, 0.0f, -sy};
            const float down = 0.10f;  // aimed a little at the floor ahead
            for (float side : {-1.0f, 1.0f}) {
                // On the hull's nose (see applyVehicle in march.comp).
                SpotLight l{};
                const float local[3] = {side * 0.44f, 0.86f, 0.90f};
                for (int i = 0; i < 3; ++i) {
                    l.position[i] = vehicle.body.pos[i] / vs + (right[i] * local[0] + fwd[i] * local[2]) / vs;
                }
                l.position[1] += local[1] / vs;
                l.direction[0] = fwd[0] * std::cos(down);
                l.direction[1] = -std::sin(down);
                l.direction[2] = fwd[2] * std::cos(down);
                l.colour[0] = 3.2f, l.colour[1] = 2.9f, l.colour[2] = 2.4f;
                l.range = 45.0f / vs;
                l.outerAngle = 0.52f;  // ~30 degrees
                l.innerAngle = 0.22f;
                out.push_back(l);
            }
        }
        return out;
    }

    VehicleView view(float vs, bool lights) const {
        VehicleView v;
        v.visible = vehiclePlaced;
        for (int i = 0; i < 3; ++i) v.position[i] = vehicle.body.pos[i] / vs;
        v.yaw = vehicle.yaw;
        v.drillPitch = vehicle.drillPitch;
        v.drillSpin = vehicle.drillSpin;
        v.lights = lights;
        return v;
    }
};

CameraState toCameraState(const FlyCamera& cam, float voxelSize, uint32_t w, uint32_t h, const ViewEffects& fx) {
    CameraState s{};
    s.position[0] = cam.x / voxelSize;
    s.position[1] = cam.y / voxelSize;
    s.position[2] = cam.z / voxelSize;
    cam.basis(s.forward, s.right, s.up);
    s.tanHalfFov = std::tan(cam.fovY * 0.5f);
    s.aspect = float(w) / float(h);
    s.lamp = fx.lamp;
    s.microRadius = fx.microM / voxelSize;
    for (int i = 0; i < 3; ++i) {
        s.sonarOrigin[i] = fx.sonarOrigin[i] / voxelSize;
    }
    s.sonarRadius = fx.sonarRadius / voxelSize;
    s.sonarRange = fx.sonarRange / voxelSize;
    s.gasFog = fx.gasFog;
    s.sonarXray = fx.sonarXray;
    s.horror = fx.horror;
    s.noDust = fx.noDust;
    s.noMotes = fx.noMotes;
    s.abVariantB = fx.abB;
    s.prepass = fx.prepass;
    s.bounce = fx.bounce;
    return s;
}

std::string shaderDirectory() {
    const char* base = SDL_GetBasePath();
    return std::string(base != nullptr ? base : "./") + "shaders";
}

// The loading screen's flyover (copied next to the exe by the build).
std::string loadingVideoPath() {
    const char* base = SDL_GetBasePath();
    return std::string(base != nullptr ? base : "./") + "assets/loading/sinkhole.mpg";
}

// Where each loading step sits on the progress bar (0..1), roughly by how
// long it takes on an RTX 3070 laptop with a cold shader cache.
constexpr float kLoadMemory = 0.0f, kLoadShaders = 0.04f, kLoadWorld = 0.30f, kLoadSound = 0.86f,
                kLoadLight = 0.88f;

// Turns the engine's startup reports into the loading screen's text.
void reportLoad(LoadingScreen& screen, const Options& o, LoadStep step, int done, int total) {
    const float f = total > 0 ? float(done) / float(total) : 0.0f;
    char detail[96];
    switch (step) {
    case LoadStep::Memory:
        std::snprintf(detail, sizeof(detail), "VOLUMES FOR A %.0f X %.0f M WINDOW OF %.0f CM VOXELS", o.extentM,
                      o.world == 1 && !o.heightGiven ? 128.0f : o.heightM, o.voxelCm);
        screen.setStatus("RESERVING GPU MEMORY", detail, kLoadMemory + f * (kLoadShaders - kLoadMemory));
        break;
    case LoadStep::Shaders:
        std::snprintf(detail, sizeof(detail), "%d OF %d GPU PASSES READY", done, total);
        screen.setStatus("COMPILING SHADERS", detail, kLoadShaders + f * (kLoadWorld - kLoadShaders));
        break;
    case LoadStep::World:
        std::snprintf(detail, sizeof(detail), "ROCK, WATER, LAVA, GAS AND PLANTS   %d OF %d COLUMNS", done, total);
        screen.setStatus(!o.loadPath.empty() ? "LOADING THE SAVED WORLD"
                         : o.world == 1      ? "CARVING THE SINKHOLE"
                                             : "GENERATING THE CAVES",
                         detail, kLoadWorld + f * (kLoadSound - kLoadWorld));
        break;
    }
}

std::string assetDirectory() {
    const char* base = SDL_GetBasePath();
    return std::string(base != nullptr ? base : "./") + "assets";
}

const char* const kTestModels[] = {"miner.fvm", "hound.fvm", "fungus.fvm"};

// What K places in turn: the test models, then the asset editor's own
// (my-models next to the exe; looked at again on every press).
std::vector<std::string> placeableModels() {
    std::vector<std::string> list;
    for (const char* name : kTestModels) list.push_back(assetDirectory() + "/models/" + name);
    const char* base = SDL_GetBasePath();
    std::error_code ec;
    std::vector<std::string> mine;
    for (const auto& e : std::filesystem::directory_iterator(std::string(base != nullptr ? base : "./") + "my-models", ec)) {
        const std::string ext = e.path().extension().string();
        if (ext == ".fvm" || ext == ".vox") mine.push_back(e.path().string());
    }
    std::sort(mine.begin(), mine.end());
    list.insert(list.end(), mine.begin(), mine.end());
    return list;
}

// Loads the models asked for on the command line and places them; models
// without a place go in a row in front of the camera.
// What the cave creatures know of the player.
Ecology::Player ecologyPlayer(const FlyCamera& cam, const Avatar& avatar, bool lamp) {
    Ecology::Player p;
    p.eye[0] = cam.x;
    p.eye[1] = cam.y;
    p.eye[2] = cam.z;
    float r[3], u[3];
    cam.basis(p.forward, r, u);
    if (avatar.mode == Avatar::Mode::Walk) {
        for (int k = 0; k < 3; ++k) p.feet[k] = avatar.player.pos[k];
    } else if (avatar.mode == Avatar::Mode::Drive) {
        for (int k = 0; k < 3; ++k) p.feet[k] = avatar.vehicle.body.pos[k];
    } else {
        p.feet[0] = cam.x;
        p.feet[1] = cam.y - Avatar::kEye;
        p.feet[2] = cam.z;
    }
    p.lamp = lamp && avatar.mode != Avatar::Mode::Drive;
    p.lampCos = std::cos(0.46f);  // the helmet lamp's outer cone (Avatar::spots)
    p.lampRangeM = 32.0f;
    p.onFoot = avatar.mode == Avatar::Mode::Walk;
    return p;
}

// The helmet lamp (the first spot when on foot with the lamp on) stutters
// while the stalker is near.
std::vector<SpotLight> lampDimmed(std::vector<SpotLight> spots, const Avatar& avatar, bool lamp, float level) {
    if (lamp && avatar.mode != Avatar::Mode::Drive && !spots.empty()) {
        for (float& c : spots[0].colour) c *= level;
    }
    return spots;
}

// The stalker's strike knocks the player back.
void applyShove(Ecology& ecology, Avatar& avatar) {
    float shove[3];
    if (!ecology.takeShove(shove) || avatar.mode != Avatar::Mode::Walk) return;
    for (int k = 0; k < 3; ++k) avatar.player.vel[k] += shove[k];
    avatar.player.onGround = false;
}

void playEcologySounds(Ecology& ecology, Soundscape* soundscape) {
    for (const Ecology::SoundEvent& ev : ecology.takeSoundEvents()) {
        if (!soundscape) continue;
        switch (ev.kind) {
        case Ecology::SoundEvent::Chitter: soundscape->playAt(audio::Shot::Chitter, ev.position, 0.35f); break;
        case Ecology::SoundEvent::Bite: soundscape->playAt(audio::Shot::Nibble, ev.position, 0.3f); break;
        case Ecology::SoundEvent::Scurry: soundscape->playAt(audio::Shot::Scurry, ev.position, 0.45f); break;
        case Ecology::SoundEvent::Click: soundscape->playAt(audio::Shot::Click, ev.position, 0.9f); break;
        case Ecology::SoundEvent::Screech: soundscape->playAt(audio::Shot::Screech, ev.position, 1.6f); break;
        case Ecology::SoundEvent::Kill: soundscape->playAt(audio::Shot::Crunch, ev.position, 1.0f); break;
        }
    }
}

void placeModels(Creatures& creatures, Engine& engine, const Options& o, const FlyCamera& cam) {
    std::vector<Options::ModelSpawn> list = o.models;
    if (o.creatures) {
        for (const char* name : kTestModels) list.push_back({assetDirectory() + "/models/" + name, false, {}});
    }
    int row = 0;
    for (const Options::ModelSpawn& m : list) {
        std::string error;
        const int id = creatures.load(engine, m.path, error);
        if (id < 0) {
            std::fprintf(stderr, "Model %s: %s\n", m.path.c_str(), error.c_str());
            continue;
        }
        const VoxelModel& vm = creatures.model(id);
        std::printf("Model %s: %zu parts, %zu voxels\n", vm.name.c_str(), vm.parts.size(), vm.solidCount());
        if (m.placed) {
            creatures.spawn(id, m.at, m.at[3] * 3.14159265f / 180.0f);
            continue;
        }
        // In a row 3 m ahead, 1.6 m apart, facing the camera.
        const float side = (float(row) - float(list.size() - 1) * 0.5f) * 1.6f;
        const float fx = std::sin(cam.yaw), fz = std::cos(cam.yaw);
        const float at[3] = {cam.x + fx * 3.0f + fz * side, cam.y - 1.65f, cam.z + fz * 3.0f - fx * side};
        creatures.spawn(id, at, cam.yaw + 3.14159265f);
        ++row;
    }
}

// --model-check: load, print, save as .fvm and load again, compare.
int checkModel(const Options& o) {
    VoxelModel m;
    std::string error;
    if (!loadModel(o.modelCheck, m, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    float lo[3], hi[3];
    m.bounds(lo, hi);
    std::printf("%s: %zu parts, %zu voxels, %.2f x %.2f x %.2f m (%.1f cm voxels)%s\n", m.name.c_str(), m.parts.size(),
                m.solidCount(), (hi[0] - lo[0]) * m.voxelMetres, (hi[1] - lo[1]) * m.voxelMetres,
                (hi[2] - lo[2]) * m.voxelMetres, m.voxelMetres * 100.0f, m.fourLegged() ? ", four-legged" : "");
    for (const ModelPart& p : m.parts) {
        std::printf("  %-14s parent %-14s size %3d %3d %3d  pivot %6.1f %6.1f %6.1f  %zu voxels\n", p.name.c_str(),
                    p.parent >= 0 ? m.parts[size_t(p.parent)].name.c_str() : "-", p.size[0], p.size[1], p.size[2],
                    p.pivot[0], p.pivot[1], p.pivot[2], p.solidCount());
    }
    const std::string out = o.modelSave.empty() ? o.modelCheck + ".check.fvm" : o.modelSave;
    VoxelModel back;
    if (!saveFvm(out, m, error) || !loadFvm(out, back, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    bool same = back.parts.size() == m.parts.size() && back.name == m.name && back.voxelMetres == m.voxelMetres;
    for (size_t i = 0; same && i < m.parts.size(); ++i) {
        const ModelPart &a = m.parts[i], &b = back.parts[i];
        same = a.name == b.name && a.parent == b.parent && a.voxels == b.voxels &&
               std::equal(a.size, a.size + 3, b.size) && std::equal(a.origin, a.origin + 3, b.origin) &&
               std::equal(a.pivot, a.pivot + 3, b.pivot);
    }
    for (int i = 0; same && i < 256; ++i) {
        same = m.palette[size_t(i)].r == back.palette[size_t(i)].r && m.palette[size_t(i)].emissive == back.palette[size_t(i)].emissive;
    }
    if (o.modelSave.empty()) std::remove(out.c_str());
    std::printf(".fvm round trip: %s\n", same ? "same" : "DIFFERENT");
    return same ? 0 : 1;
}

void printWorld(const Gpu& gpu, const Engine& engine, const Options& o) {
    std::printf("GPU: %s\n", gpu.deviceName());
    std::printf("Window: %d x %d x %d voxels (%.0f cm, %.0f x %.0f x %.0f m), %.1f M voxels, %.0f MB of GPU volumes\n",
                engine.dimX(), engine.dimY(), engine.dimZ(), o.voxelCm, o.extentM, engine.dimY() * engine.voxelSize(),
                o.extentM, double(engine.voxelCount()) / 1e6, double(engine.gpuBytes()) / (1024.0 * 1024.0));
    if (engine.worldHeight() > engine.dimY()) {
        std::printf("World: %s, %.0f m tall; the window moves up and down with the camera\n",
                    o.world == 1 ? "the jungle sinkhole" : "caves", engine.worldHeight() * engine.voxelSize());
    }
}

// The player in a saved world: camera position and angles.
std::vector<uint8_t> playerBytes(const FlyCamera& cam) {
    const float v[5] = {cam.x, cam.y, cam.z, cam.yaw, cam.pitch};
    std::vector<uint8_t> out(sizeof(v));
    std::memcpy(out.data(), v, sizeof(v));
    return out;
}
void readPlayer(const std::vector<uint8_t>& bytes, FlyCamera& cam) {
    float v[5];
    if (bytes.size() < sizeof(v)) return;
    std::memcpy(v, bytes.data(), sizeof(v));
    cam.x = v[0];
    cam.y = v[1];
    cam.z = v[2];
    cam.yaw = v[3];
    cam.pitch = v[4];
}

// Puts the camera at its start (or the saved player's place) and builds the
// world around it.
void startWorld(FlyCamera& cam, Engine& engine, const Options& o);

// The sinkhole map (shaders/map_sinkhole.glsl): 288 m of world, the window
// 128 m tall unless --height-m says otherwise, so the garden and the rim
// above it fit in one view.
constexpr float kSinkholeWorldM = 288.0f;
constexpr float kSinkholeSurfaceM = 268.8f;  // jungle floor around the hole (map z = 0)
constexpr float kSinkholeCentre[2] = {64.0f, 64.0f};

void applyWorld(EngineConfig& config, const Options& o) {
    config.world = o.world;
    if (o.world == 1) {
        if (!o.heightGiven) config.height = 128.0f;
        config.worldHeight = kSinkholeWorldM;
        config.windowLift = 16.0f;
        // The map is 96 m across inside its granite casing: a 128 m window
        // holds all of it and stays put; the camera can't leave it.
        config.fixedAcross = true;
        config.centreAcross[0] = kSinkholeCentre[0];
        config.centreAcross[1] = kSinkholeCentre[1];
    }
}

// The sinkhole's window stays put across: keep the camera a few metres
// inside it (beyond the granite casing that is all jungle rim anyway).
void keepInMap(FlyCamera& cam, const Engine& engine, const Options& o) {
    if (o.world != 1) return;
    const float half = engine.dimX() * engine.voxelSize() * 0.5f - 3.0f;
    cam.x = std::clamp(cam.x, kSinkholeCentre[0] - half, kSinkholeCentre[0] + half);
    cam.z = std::clamp(cam.z, kSinkholeCentre[1] - half, kSinkholeCentre[1] + half);
}

void placeDefaultCamera(FlyCamera& cam, const Engine& engine, const Options& o) {
    const float vs = engine.voxelSize();
    cam.x = engine.dimX() * vs * 0.5f;
    cam.y = engine.dimY() * vs * 0.5f;
    cam.z = engine.dimZ() * vs * 0.5f;
    cam.yaw = 0.6f;
    cam.pitch = -0.35f;
    if (o.world == 1) {
        // On the garden floor south-west of the plunge pool, facing the waterfall.
        cam.x = kSinkholeCentre[0] - 12.0f;
        cam.y = kSinkholeSurfaceM - 64.0f + 2.2f;
        cam.z = kSinkholeCentre[1] + 6.0f;
        cam.yaw = 0.45f;
        cam.pitch = 0.3f;
    }
    if (o.hasCamera) {
        cam.x = o.camera[0];
        cam.y = o.camera[1];
        cam.z = o.camera[2];
        cam.yaw = o.camera[3] * 3.14159265f / 180.0f;
        cam.pitch = o.camera[4] * 3.14159265f / 180.0f;
    }
}

void startWorld(FlyCamera& cam, Engine& engine, const Options& o) {
    placeDefaultCamera(cam, engine, o);
    if (!o.loadPath.empty()) {
        std::vector<uint8_t> player;
        std::string error;
        if (engine.loadWorld(o.loadPath, player, error)) {
            readPlayer(player, cam);
            std::printf("Loaded %s (%zu changed chunks)\n", o.loadPath.c_str(), engine.stats().storedChunks);
            return;
        }
        std::fprintf(stderr, "Could not load: %s\n", error.c_str());
    }
    const float vs = engine.voxelSize();
    const float at[3] = {cam.x / vs, cam.y / vs, cam.z / vs};
    engine.placeWindow(at);
    engine.generateWorld();
}

// Headless camera path: position at this frame from the waypoints.
bool waypointAt(const Options& o, int frame, float out[3]) {
    if (o.waypoints.empty()) return false;
    const auto& w = o.waypoints;
    if (frame <= int(w.front()[0])) {
        for (int i = 0; i < 3; ++i) out[i] = w.front()[1 + i];
        return true;
    }
    for (size_t k = 1; k < w.size(); ++k) {
        if (frame <= int(w[k][0])) {
            const float span = std::max(1.0f, w[k][0] - w[k - 1][0]);
            const float t = (float(frame) - w[k - 1][0]) / span;
            for (int i = 0; i < 3; ++i) out[i] = w[k - 1][1 + i] + (w[k][1 + i] - w[k - 1][1 + i]) * t;
            return true;
        }
    }
    for (int i = 0; i < 3; ++i) out[i] = w.back()[1 + i];
    return true;
}

int runHeadless(const Options& o) {
    // Unbuffered, so a run that stops shows exactly where.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Gpu gpu(nullptr, o.validation);
    // --loading-shot: the loading screen, fed by the engine's startup reports,
    // saved when the bar passes a few marks (the window shows the same).
    std::unique_ptr<LoadingScreen> loading;
    const uint64_t loadStart = SDL_GetPerformanceCounter();
    auto loadSeconds = [&]() {
        return double(SDL_GetPerformanceCounter() - loadStart) / double(SDL_GetPerformanceFrequency());
    };
    int loadingShots = 0;
    float nextMark = 0.0f;
    auto saveLoading = [&]() {
        const std::string path = o.loadingShot.substr(0, o.loadingShot.rfind('.')) + "_" +
                                 std::to_string(++loadingShots) + ".ppm";
        loading->saveFrame(path, o.width, o.height, loadSeconds() + 3.0 * loadingShots);
        std::printf("Saved %s (%.0f%%, %.2f s)\n", path.c_str(), loading->progress() * 100.0f, loadSeconds());
    };
    if (!o.loadingShot.empty()) {
        loading = std::make_unique<LoadingScreen>(gpu, shaderDirectory(), loadingVideoPath());
        loading->setTitle("FLOW VOXEL ENGINE", o.world == 1 ? "THE JUNGLE SINKHOLE" : "THE CAVES");
        loading->setStatus("STARTING UP", "", 0.0f);
    }
    EngineConfig config;
    if (loading) {
        config.onLoadProgress = [&](LoadStep step, int done, int total) {
            reportLoad(*loading, o, step, done, total);
            if (loading->progress() >= nextMark) {
                saveLoading();
                nextMark = loading->progress() < 0.2f ? 0.2f : loading->progress() + 0.3f;
            }
        };
    }
    config.voxelSize = o.voxelCm / 100.0f;
    config.extent = o.extentM;
    config.height = o.heightM;
    applyWorld(config, o);
    config.renderWidth = std::max(8u, uint32_t(float(o.width) * o.renderScale));
    config.renderHeight = std::max(8u, uint32_t(float(o.height) * o.renderScale));
    config.shaderDir = shaderDirectory();
    config.lightIterations = o.lightIterations;
    config.lightConvergeSteps = o.lightConverge;
    config.springBrickBudget = uint32_t(std::max(0, o.springBudget));
    config.lightWindowCells = std::max(8, int(o.lightWindowM / (o.voxelCm / 100.0f) / 4.0f));
    config.plantSpeed = o.plantSpeed;
    config.streamChunksPerFrame = o.streamChunks;
    Engine engine(gpu, config);
    printWorld(gpu, engine, o);
    FlyCamera cam;
    startWorld(cam, engine, o);
    if (loading) {
        engine.setLoadProgress(nullptr);
        loading->setStatus("SETTLING LIGHT", "LAVA, DAYLIGHT AND BEACONS SPREAD THEIR LIGHT THROUGH THE CAVES",
                           kLoadLight + 0.5f * (1.0f - kLoadLight));
        saveLoading();
        std::printf("Engine started in %.2f s\n", loadSeconds());
    }
    if (o.listSources) {
        const char* names[] = {"", "", "", "", "inlet", "", "lava vent", "toxic vent", "explosive vent", "seep"};
        const float vs = engine.voxelSize();
        for (const Engine::Source& src : engine.findSources()) {
            std::printf("%-15s %7.1f %7.1f %7.1f\n", names[src.material], src.voxel[0] * vs, src.voxel[1] * vs,
                        src.voxel[2] * vs);
        }
    }

    ViewEffects fx;
    fx.microM = o.microM;
    fx.sonarRange = o.sonarRangeM;
    fx.sonarRadius = o.sonarM;
    fx.gasFog = !o.noFog;
    fx.sonarXray = !o.noXray;
    fx.horror = !o.classic;
    fx.noDust = o.noDust;
    fx.noMotes = o.noMotes;
    fx.abB = o.abB;
    fx.prepass = o.prepass;
    fx.bounce = !o.noBounce;
    fx.sonarOrigin[0] = cam.x;
    fx.sonarOrigin[1] = cam.y;
    fx.sonarOrigin[2] = cam.z;
    Creatures creatures;
    placeModels(creatures, engine, o, cam);
    Ecology ecology(engine.voxelSize());
    ecology.enabled = o.ecology;
    ecology.tuning.plantSpeed = float(o.plantSpeed);
    ecology.tuning.timeScale = o.ecoSpeed;
    if (o.ecology) {
        std::string error;
        if (!ecology.init(engine, error)) {
            std::fprintf(stderr, "Cave creatures: %s\n", error.c_str());
            ecology.enabled = false;
        }
    }
    Lungs lungs;
    if (o.lungsAt[0] >= 0.0f) lungs.setState(o.lungsAt[0], o.lungsAt[1]);
    Avatar avatar;
    if (o.startDriving) {
        avatar.bringVehicle(cam, 0.0f);
        avatar.enterVehicle();
    } else if (o.startWalking) {
        avatar.startWalking(cam);
    }
    if (o.mapView) {
        MapViewState map;
        map.open = true;
        map.yaw = o.mapAngles[0] * 3.14159265f / 180.0f;
        map.pitch = o.mapAngles[1] * 3.14159265f / 180.0f;
        map.distance = o.mapAngles[2] / engine.voxelSize();
        map.cutAbove = o.mapAngles[3] / engine.voxelSize();
        engine.setMapView(map);
    }

    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = gpu.commandPool();
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(gpu.device(), &alloc, &cmd));
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFence(gpu.device(), &fenceInfo, nullptr, &fence));

    Tools tools(engine.voxelSize());
    tools.showCrosshair = false;
    audio::AudioMixer mixer(48000.0f, o.speakers == "5.1" ? audio::Layout::Surround51 : audio::Layout::Stereo);
    Soundscape soundscape(mixer, engine.voxelSize());
    std::vector<float> wav;
    std::vector<float> block(size_t(1600 * mixer.channels()));
    uint64_t gasBlasts = 0;
    double worstTick = 0.0;
    int worstTickFrame = 0;
    // Saving a snapshot leaves the GPU idle while the file is written, and a
    // laptop GPU drops its clocks: the next frames run slow on every pass.
    // Those frames are reported, but kept out of the clean worst tick.
    double worstCleanTick = 0.0;
    int worstCleanFrame = 0;
    int lastSnapFrame = -1000;
    double typicalTick = 0.0;  // running average, for spotting spikes
    // The flow tick's steps: sum and worst of each, and the steps of the worst tick.
    double flowSum[FrameStats::kFlowParts] = {}, flowMax[FrameStats::kFlowParts] = {},
           flowAtWorst[FrameStats::kFlowParts] = {};
    double brickSum = 0.0;
    uint32_t bricksAtWorst = 0, gasTilesAtWorst = 0;

    double sumSim = 0, sumGas = 0, sumLight = 0, sumMarch = 0, sumAudio = 0, maxAudio = 0;
    int counted = 0;
    double worstGpuFrame = 0.0, worstStream = 0.0, worstWall = 0.0, sumMoveFrames = 0.0;
    int worstGpuFrameAt = 0, worstWallAt = 0, gpuFramesOver10 = 0, moveFrames = 0;
    uint32_t lastMoves = 0;
    double settledSim = 0, settledGas = 0, settledLight = 0, settledMarch = 0;
    int settled = 0;
    for (int frame = 0; frame < o.frames; ++frame) {
        if (frame == o.frames - 1 && !o.screenshot.empty()) {
            const FrameStats& s = engine.stats();
            char l1[128];
            std::snprintf(l1, sizeof(l1), "GPU MS   LIQUID %.2f   GAS %.2f   LIGHT %.2f   MARCH %.2f", s.simMs, s.gasMs,
                          s.lightMs, s.marchMs);
            engine.setOverlayText({"HEADLESS TEST", l1});
        }
        const float time = float(frame) / 30.0f;
        float along[3];
        if (waypointAt(o, frame, along)) {
            cam.x = along[0];
            cam.y = along[1];
            cam.z = along[2];
        }
        if (o.orbit) {
            const float* ob = o.orbitArgs;
            const float turn = 6.28318531f * float(std::max(0, frame - int(ob[5]))) / std::max(1.0f, ob[4]);
            cam.x = ob[0] + std::sin(turn) * ob[2];
            cam.z = ob[1] + std::cos(turn) * ob[2];
            cam.y = ob[3];
            cam.yaw = turn + 3.14159265f;  // facing the middle
        }
        const uint64_t frameStart = SDL_GetPerformanceCounter();
        if (std::find(o.pings.begin(), o.pings.end(), frame) != o.pings.end()) {
            fx.sonarOrigin[0] = cam.x;
            fx.sonarOrigin[1] = cam.y;
            fx.sonarOrigin[2] = cam.z;
            fx.sonarRadius = 0.01f;
        } else if (!o.pings.empty() && fx.sonarRadius > 0.0f) {
            fx.sonarRadius += kSonarSpeed / 30.0f;
            if (fx.sonarRadius > fx.sonarRange * 1.4f) fx.sonarRadius = 0.0f;
        }
        bool held = false, pressed = false;
        for (const ScriptEvent& ev : o.script) {
            if (ev.kind == ScriptEvent::Use && frame >= ev.frame && frame < ev.frame + ev.holdFrames) {
                const Tools::Tool kTools[] = {Tools::Tool::Pickaxe, Tools::Tool::Drill, Tools::Tool::Charge,
                                              Tools::Tool::Beacon, Tools::Tool::BigCharge, Tools::Tool::Scraper};
                tools.select(kTools[std::clamp(ev.tool, 0, 5)]);
                held = true;
                pressed = pressed || frame == ev.frame;
            }
            if (ev.frame != frame || ev.kind == ScriptEvent::Use) continue;
            if (ev.kind == ScriptEvent::Dig) tools.digAt(engine, ev.position, ev.radius);
            if (ev.kind == ScriptEvent::Charge) tools.placeCharge(ev.position);
            if (ev.kind == ScriptEvent::BigCharge) tools.placeCharge(ev.position, true);
            if (ev.kind == ScriptEvent::Beacon) tools.placeBeacon(engine, ev.position);
            if (ev.kind == ScriptEvent::Detonate) tools.detonateAll(time);
            if (ev.kind == ScriptEvent::Grazer) ecology.spawnGrazer(ev.position);
            if (ev.kind == ScriptEvent::Stalker) ecology.spawnStalker(ev.position);
            if (ev.kind == ScriptEvent::Scrape) tools.scrapeAt(engine, ev.position);
            std::printf("frame %4d | %s\n", frame,
                        ev.kind == ScriptEvent::Dig      ? "dig"
                        : ev.kind == ScriptEvent::Grazer ? "grazer placed"
                        : ev.kind == ScriptEvent::Stalker ? "stalker placed"
                        : ev.kind == ScriptEvent::Scrape ? "scrape"
                        : ev.kind == ScriptEvent::Charge ? "charge placed"
                        : ev.kind == ScriptEvent::BigCharge ? "big charge placed"
                        : ev.kind == ScriptEvent::Beacon ? "beacon placed"
                                                         : "detonate");
        }
        // Scripted controls for the player or the vehicle.
        {
            float in[4] = {};
            for (const auto& ev : o.inputs) {
                if (frame >= int(ev[0]) && frame < int(ev[0] + ev[1])) {
                    for (int i = 0; i < 4; ++i) in[i] = ev[2 + i];
                }
            }
            const float vs = engine.voxelSize();
            const float dt = 1.0f / 30.0f;
            if (avatar.mode == Avatar::Mode::Drive) {
                VehicleInput vi;
                vi.throttle = in[0];
                vi.steer = in[1];
                vi.drill = in[2] > 0.5f;
                vi.pitchRate = in[3] * 3.14159265f / 180.0f;
                if (updateVehicle(avatar.vehicle, vi, engine, vs, dt)) {
                    float at[3];
                    drillPoint(avatar.vehicle, at);
                    tools.vehicleBite(at);
                }
                tools.setVehicleDrilling(avatar.vehicle.drilling);
            } else if (avatar.mode == Avatar::Mode::Walk) {
                PlayerInput pi;
                pi.forward = in[0];
                pi.strafe = in[1];
                pi.jump = in[2] > 0.5f;
                pi.yaw = cam.yaw;
                updatePlayer(avatar.player, pi, engine.nearby(), vs, dt);
            }
            avatar.placeCamera(cam, engine.nearby(), vs, dt);
            float centre[3];
            avatar.nearbyCentre(cam, vs, centre);
            engine.setNearbyCentre(centre);
            engine.setVehicle(avatar.view(vs, true));
            const float camPos[3] = {cam.x, cam.y, cam.z};
            creatures.update(engine, dt, time, camPos);
            if (avatar.mode != Avatar::Mode::Fly && frame % 30 == 0) {
                const Body& b = avatar.mode == Avatar::Mode::Drive ? avatar.vehicle.body : avatar.player;
                std::printf("frame %4d | %s at %.2f %.2f %.2f m  %s%s%s\n", frame,
                            avatar.mode == Avatar::Mode::Drive ? "vehicle" : "player", b.pos[0], b.pos[1], b.pos[2],
                            b.onGround ? "ground" : "air", b.water > 0.3f ? " water" : "",
                            avatar.mode == Avatar::Mode::Drive && avatar.vehicle.drilling ? " drilling" : "");
            }
        }
        const int firedBefore = tools.detonations();
        tools.update(engine, time, 1.0f / 30.0f, held, pressed && avatar.mode != Avatar::Mode::Drive);
        if (tools.detonations() != firedBefore) {
            std::printf("frame %4d | %d charge(s) went off\n", frame, tools.detonations() - firedBefore);
        }
        ecology.update(engine, creatures.views(), ecologyPlayer(cam, avatar, fx.lamp), tools.soundEvents(), 1.0f / 30.0f,
                       time);
        applyShove(ecology, avatar);
        playEcologySounds(ecology, o.audioWav.empty() ? nullptr : &soundscape);
        if (o.audioWav.empty()) tools.takeSoundEvents();  // nothing else hears them
        if (o.ecoStats && frame % 30 == 0) {
            std::printf("frame %4d | %s\n", frame, ecology.describe().c_str());
            ecology.printCreatures();
        }
        VK_CHECK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
        engine.setSpots(lampDimmed(avatar.spots(cam, engine.voxelSize(), fx.lamp, 1.0f / 30.0f, false), avatar, fx.lamp,
                                   ecology.lampLevel()));
        {
            const float vs = engine.voxelSize();
            const float head[3] = {cam.x / vs, cam.y / vs, cam.z / vs};
            engine.setAirProbe(head);
            engine.setBreath(lungs.view());
        }
        engine.recordFrame(cmd, 0,
                           toCameraState(cam, engine.voxelSize(), config.renderWidth, config.renderHeight, fx), time,
                           1);
        VK_CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        VK_CHECK(vkQueueSubmit(gpu.queue(), 1, &submit, fence));
        gpu.waitFence(fence, ("headless frame " + std::to_string(frame)).c_str());
        VK_CHECK(vkResetFences(gpu.device(), 1, &fence));
        engine.collectStats(0);
        {
            const int coughsBefore = lungs.coughs();
            const bool wasChoking = lungs.choking();
            lungs.update(engine.air(), avatar.mode == Avatar::Mode::Drive, 1.0f / 30.0f);
            if ((frame % 30 == 0 && (lungs.sporesHere() > 0.001f || lungs.load() > 0.0f)) ||
                (lungs.choking() && !wasChoking)) {
                std::printf("frame %4d | breath: spores here %.2f  load %.2f  health %.2f%s%s\n", frame,
                            lungs.sporesHere(), lungs.load(), lungs.health(),
                            lungs.coughs() != coughsBefore ? "  cough" : "", lungs.choking() ? "  CHOKED" : "");
            }
            if (lungs.comeRound()) std::printf("frame %4d | breath: came round\n", frame);
        }
        if (o.trace) {
            const FrameStats& t = engine.stats();
            std::printf("trace %d | moves %u pending %u stored %zu | gpu %.2f ms\n", frame, t.windowMoves,
                        t.pendingChunks, t.storedChunks, t.gpuTotalMs);
        }
        const FrameStats& s = engine.stats();
        gasBlasts += s.gasBlasts;
        // The large-world gate: every frame's GPU time, and the CPU's.
        const double wallMs = double(SDL_GetPerformanceCounter() - frameStart) * 1000.0 /
                              double(SDL_GetPerformanceFrequency());
        if (frame >= 2) {
            if (s.gpuTotalMs > worstGpuFrame) {
                worstGpuFrame = s.gpuTotalMs;
                worstGpuFrameAt = frame;
            }
            if (s.gpuTotalMs > 10.0) {
                ++gpuFramesOver10;
                std::printf("frame %4d | SLOW frame %.2f ms: stream %.2f liquid %.2f gas %.2f light %.2f march %.2f | "
                            "moves %u pending %u | stream: %s\n",
                            frame, s.gpuTotalMs, s.streamMs, s.simMs, s.gasMs, s.lightMs, s.marchMs, s.windowMoves,
                            s.pendingChunks, s.streamParts.c_str());
            }
            if (wallMs - s.gpuTotalMs > 30.0) {  // the CPU, not the GPU, held this frame up
                std::printf("frame %4d | SLOW wall %.1f ms (streaming CPU %.1f ms, GPU %.2f ms, chunks packed %u)\n",
                            frame, wallMs, s.streamCpuMs, s.gpuTotalMs, s.chunksSavedLastMove);
            }
            if (s.streamMs > worstStream) worstStream = s.streamMs;
            if (s.windowMoves != lastMoves) {
                sumMoveFrames += s.gpuTotalMs;
                ++moveFrames;
                lastMoves = s.windowMoves;
            }
            if (wallMs > worstWall) {
                worstWall = wallMs;
                worstWallAt = frame;
            }
        }
        if (!o.audioWav.empty()) {
            Soundscape::Listener l = listenerOf(cam);
            soundscape.update(engine, tools, l, 1.0f / 30.0f, false);
            mixer.render(block.data(), 1600);
            wav.insert(wav.end(), block.begin(), block.end());
        }
        const bool snapNow = std::find(o.snapFrames.begin(), o.snapFrames.end(), frame) != o.snapFrames.end() ||
                             (o.snapEvery > 0 && frame % o.snapEvery == 0 && frame >= (o.orbit ? int(o.orbitArgs[5]) : 0));
        if (!o.screenshot.empty() && snapNow) {
            const std::string path = o.screenshot.substr(0, o.screenshot.rfind('.')) + "_f" + std::to_string(frame) + ".ppm";
            engine.saveScreenshot(path);
            std::printf("Saved %s\n", path.c_str());
            lastSnapFrame = frame;
        }
        if (s.gasBlasts > 0) {
            const float vs = engine.voxelSize();
            std::printf("frame %4d | burning gas blew out rock in %u places (first at %.1f, %.1f, %.1f m)\n", frame,
                        s.gasBlasts, s.firstGasBlast[0] * vs, s.firstGasBlast[1] * vs, s.firstGasBlast[2] * vs);
        }
        const double tick = s.simMs + s.gasMs;
        const bool afterSnap = frame - lastSnapFrame <= 30;
        if (frame >= 2 && tick > worstTick) {
            worstTick = tick;
            worstTickFrame = frame;
            std::copy(std::begin(s.flowParts), std::end(s.flowParts), flowAtWorst);
            bricksAtWorst = s.activeBricks;
            gasTilesAtWorst = s.activeGasTiles;
        }
        if (frame >= 2 && !afterSnap && tick > worstCleanTick) {
            worstCleanTick = tick;
            worstCleanFrame = frame;
        }
        // Spikes: print every pass, so a slow tick can be told apart from a
        // slow GPU (when the march and light are slow too).
        if (frame >= 30 && tick > std::max(2.5, 2.0 * typicalTick)) {
            std::printf("frame %4d | SPIKE tick %.2f ms (typical %.2f): liquid %.2f ms (%u bricks, %u lava changes) | "
                        "gas %.2f ms (%u tiles) | light %.2f ms | march %.2f ms%s\n",
                        frame, tick, typicalTick, s.simMs, s.activeBricks, s.materialChanges, s.gasMs,
                        s.activeGasTiles, s.lightMs, s.marchMs, afterSnap ? " | after a snapshot" : "");
        }
        if (frame >= 2) typicalTick = typicalTick == 0.0 ? tick : typicalTick * 0.95 + tick * 0.05;
        if (frame >= 2) {
            sumSim += s.simMs;
            sumGas += s.gasMs;
            sumLight += s.lightMs;
            sumMarch += s.marchMs;
            sumAudio += s.audioMs;
            maxAudio = std::max(maxAudio, s.audioMs);
            for (int k = 0; k < FrameStats::kFlowParts; ++k) {
                flowSum[k] += s.flowParts[k];
                flowMax[k] = std::max(flowMax[k], s.flowParts[k]);
            }
            brickSum += s.activeBricks;
            ++counted;
            if (s.lightStepsLeft == 0) {
                settledSim += s.simMs;
                settledGas += s.gasMs;
                settledLight += s.lightMs;
                settledMarch += s.marchMs;
                ++settled;
            }
        }
        if (frame % 30 == 0 || frame == o.frames - 1) {
            std::printf("frame %4d | liquid %.2f ms (%u bricks, %u lava changes) | gas %.2f ms (%u tiles, %u burning) | "
                        "light %.2f ms (%s, bounce %.2f) | march %.2f ms | stream %.2f ms | total %.2f ms\n",
                        frame, s.simMs, s.activeBricks, s.materialChanges, s.gasMs, s.activeGasTiles, s.fireTiles,
                        s.lightMs, s.lightStepsLeft > 0 ? "settling" : (s.lightWindow ? "window" : "off"), s.bounceMs, s.marchMs,
                        s.streamMs, s.gpuTotalMs);
            if (!o.waypoints.empty()) {
                std::printf("           at %.1f, %.1f, %.1f m | window moved %u times, %u chunks to generate, "
                            "%zu changed chunks kept (%.1f KB)\n",
                            cam.x, cam.y, cam.z, s.windowMoves, s.pendingChunks, s.storedChunks,
                            double(s.storedBytes) / 1024.0);
            }
        }
    }
    {
        const PickResult& pk = engine.pick();
        const float vs = engine.voxelSize();
        if (pk.valid) {
            std::printf("Crosshair on material %u at %.1f, %.1f, %.1f m (normal %.0f, %.0f, %.0f), %.1f m away\n",
                        pk.material, pk.position[0] * vs, pk.position[1] * vs, pk.position[2] * vs, pk.normal[0],
                        pk.normal[1], pk.normal[2], pk.distance * vs);
        } else {
            std::printf("Crosshair on nothing\n");
        }
    }
    if (o.waterStats) {
        vkDeviceWaitIdle(gpu.device());
        const Engine::WaterStats ws = engine.waterStats();
        const double cell = double(engine.voxelSize()) * engine.voxelSize() * engine.voxelSize();
        std::printf("Water: %.0f m3 in %llu cells; pooled %.0f m3 (%.0f%%) in %llu still, nearly full cells\n",
                    ws.units / 255.0 * cell, static_cast<unsigned long long>(ws.wetCells), ws.poolUnits / 255.0 * cell,
                    ws.units > 0 ? 100.0 * ws.poolUnits / ws.units : 0.0, static_cast<unsigned long long>(ws.poolCells));
        for (const Engine::WaterStats::Pool& p : ws.pools) {
            const float vs = engine.voxelSize();
            std::printf("  pool %6.0f m3, centre at %6.1f %6.1f %6.1f m", p.units / 255.0 * cell, p.sum[0] * vs,
                        p.sum[1] * vs, p.sum[2] * vs);
            if (p.surface[1] >= 0) {
                std::printf(", open surface at %.1f %.1f %.1f m", p.surface[0] * vs, (p.surface[1] + 1) * vs,
                            p.surface[2] * vs);
            }
            std::printf("\n");
        }
    }
    if (o.plantStats) {
        vkDeviceWaitIdle(gpu.device());
        std::vector<std::array<float, 3>> where;
        std::vector<uint8_t> volume;
        const std::array<uint64_t, 64> n =
            engine.materialCounts(o.findMaterial, &where, o.findMaterial >= 0 ? &volume : nullptr);
        // Each find, with a camera place that looks at it across open air
        // (8 m of air ahead on the level, 1 m up), if there is one.
        const int* dims = engine.dims();
        const float vs = engine.voxelSize();
        auto air = [&](int x, int y, int z) {
            if (x < 0 || y < 0 || z < 0 || x >= dims[0] || y >= dims[1] || z >= dims[2]) return false;
            return volume[size_t(x) + size_t(dims[0]) * (size_t(y) + size_t(dims[1]) * size_t(z))] == 0;
        };
        if (!volume.empty()) {
            // Finds with nothing under them (for sand and mud: hanging ones).
            size_t hanging = 0;
            for (int z = 0; z < dims[2]; ++z)
                for (int y = 1; y < dims[1]; ++y)
                    for (int x = 0; x < dims[0]; ++x)
                        if (volume[size_t(x) + size_t(dims[0]) * (size_t(y) + size_t(dims[1]) * size_t(z))] == o.findMaterial &&
                            air(x, y - 1, z)) {
                            if (hanging < 8)
                                std::printf("  material %d hangs at %.1f %.1f %.1f m\n", o.findMaterial,
                                            float(x + engine.windowOrigin()[0]) * engine.voxelSize(),
                                            float(y + engine.windowOrigin()[1]) * engine.voxelSize(),
                                            float(z + engine.windowOrigin()[2]) * engine.voxelSize());
                            ++hanging;
                        }
            std::printf("  material %d: %zu voxels with air under them\n", o.findMaterial, hanging);
        }
        int shown = 0;
        for (size_t i = 0; i < where.size() && shown < 40; ++i) {
            const int v[3] = {int(where[i][0] / vs) - engine.windowOrigin()[0], int(where[i][1] / vs) - engine.windowOrigin()[1],
                              int(where[i][2] / vs) - engine.windowOrigin()[2]};
            const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& dd : dirs) {
                bool open = true;
                for (int k = 2; k <= 40 && open; ++k) open = air(v[0] + dd[0] * k, v[1] + 5, v[2] + dd[1] * k);
                if (!open) continue;
                const float yaw = std::atan2(float(-dd[0]), float(-dd[1])) * 57.29578f;
                std::printf("  material %d at %.1f %.1f %.1f m: view --camera %.1f,%.1f,%.1f,%.0f,-15\n", o.findMaterial,
                            where[i][0], where[i][1], where[i][2], where[i][0] + dd[0] * 5.0f, where[i][1] + 1.0f,
                            where[i][2] + dd[1] * 5.0f, yaw);
                ++shown;
                break;
            }
        }
        std::printf("Plants: moss %llu, fungi %llu, vines %llu, dead vines %llu voxels (beacon %llu)\n",
                    static_cast<unsigned long long>(n[11]), static_cast<unsigned long long>(n[12]),
                    static_cast<unsigned long long>(n[13]), static_cast<unsigned long long>(n[14]),
                    static_cast<unsigned long long>(n[10]));
        uint64_t spikes = 0;
        for (int i = 17; i < 23; ++i) spikes += n[size_t(i)];
        std::printf("Crystals: crust %llu, spikes %llu voxels; sand %llu, mud %llu voxels\n",
                    static_cast<unsigned long long>(n[16]), static_cast<unsigned long long>(spikes),
                    static_cast<unsigned long long>(n[23]), static_cast<unsigned long long>(n[24]));
        std::printf("Spore fungus: cocoon shell %llu, flesh %llu, puffballs %llu voxels\n",
                    static_cast<unsigned long long>(n[25]), static_cast<unsigned long long>(n[26]),
                    static_cast<unsigned long long>(n[27]));
    }
    if (ecology.enabled) {
        std::printf("%s\n", ecology.describe().c_str());
        if (o.ecoStats) ecology.printCreatures();
    }
    std::printf("Charges set off: %d (%zu left); gas blasts: %llu\n", tools.detonations(), tools.chargeCount(),
                static_cast<unsigned long long>(gasBlasts));
    if (!o.audioWav.empty()) {
        const auto& p = soundscape.params();
        std::printf("Sound (%s): room RT60 %.2f s, mean free path %.1f m, open %.0f%%, wet %.2f; %d sounding cells; "
                    "peak %.2f\n",
                    audio::layoutName(mixer.layout()), p.room.rt60, p.room.size, p.room.openness * 100.0f, p.room.wet,
                    soundscape.emitterCount(), mixer.takePeak());
        std::printf("  behind rock: %d cells, %d with a way round the air (%.1f corners on average)\n",
                    soundscape.hiddenCount(), soundscape.pathCount(), soundscape.averageTurns());
        std::printf("  late tail from  FL %.2f  FR %.2f  C %.2f  SL %.2f  SR %.2f\n", p.room.lateShare[audio::FL],
                    p.room.lateShare[audio::FR], p.room.lateShare[audio::FC], p.room.lateShare[audio::SL],
                    p.room.lateShare[audio::SR]);
        std::printf("  echoes (ms):");
        for (int k = 0; k < audio::RoomParams::kTaps; ++k) {
            float g = 0.0f;
            for (float v : p.room.tapGain[k]) g += v * v;
            if (g > 0.0f) std::printf(" %.1f", p.room.tapDelay[k] * 1000.0f);
        }
        std::printf("\n");
        static const char* kBedNames[] = {"water flow", "water fall", "lava", "boil", "vent", "fire", "drill"};
        for (int b = 0; b < audio::kBeds; ++b) {
            const auto& bp = p.beds[b];
            std::printf("  %-10s gain FL %.3f FR %.3f C %.3f SL %.3f SR %.3f  send %.3f  cutoff %5.0f Hz  intensity %.2f\n",
                        kBedNames[b], bp.gain[audio::FL], bp.gain[audio::FR], bp.gain[audio::FC], bp.gain[audio::SL],
                        bp.gain[audio::SR], bp.send, bp.cutoff, bp.intensity);
        }
        if (audio::writeWav(o.audioWav.c_str(), wav, 48000, mixer.channels())) {
            std::printf("Saved %s\n", o.audioWav.c_str());
        }
    }
    std::printf("Slowest flow tick (liquid + gas, edits included): %.2f ms at frame %d\n", worstTick, worstTickFrame);
    {
        const FrameStats& s = engine.stats();
        std::printf("Slowest frame on the GPU: %.2f ms at frame %d (%d frames over 10 ms); slowest window move %.2f ms; "
                    "frames that moved the window average %.2f ms\n",
                    worstGpuFrame, worstGpuFrameAt, gpuFramesOver10, worstStream,
                    moveFrames > 0 ? sumMoveFrames / moveFrames : 0.0);
        std::printf("Slowest frame end to end (CPU and GPU, waiting each frame): %.2f ms at frame %d\n", worstWall,
                    worstWallAt);
        std::printf("World: window moved %u times, now at %d, %d m; %zu changed chunks kept (%.1f KB)\n",
                    s.windowMoves, int(engine.windowOrigin()[0] * engine.voxelSize()),
                    int(engine.windowOrigin()[2] * engine.voxelSize()), s.storedChunks, double(s.storedBytes) / 1024.0);
    }
    if (!o.savePath.empty()) {
        std::string error;
        if (engine.saveWorld(o.savePath, playerBytes(cam), error)) {
            std::printf("Saved the world to %s (%zu changed chunks)\n", o.savePath.c_str(), engine.stats().storedChunks);
        } else {
            std::fprintf(stderr, "Could not save: %s\n", error.c_str());
        }
    }
    if (lastSnapFrame >= 0 && worstCleanFrame > 0) {
        std::printf("Slowest flow tick away from snapshots (30 frames after each skipped): %.2f ms at frame %d\n",
                    worstCleanTick, worstCleanFrame);
    }
    if (counted > 0) {
        static const char* kFlowNames[FrameStats::kFlowParts] = {"edits", "liquid list", "changed reset", "liquid sim",
                                                                 "gas list", "gas pass 0", "gas pass 1"};
        std::printf("Flow tick steps, average / worst / in the worst tick (%u bricks, %u gas tiles), ms; average %.0f bricks:\n",
                    bricksAtWorst, gasTilesAtWorst, brickSum / counted);
        for (int k = 0; k < FrameStats::kFlowParts; ++k) {
            std::printf("  %-16s %.3f / %.3f / %.3f\n", kFlowNames[k], flowSum[k] / counted, flowMax[k], flowAtWorst[k]);
        }
        std::printf("Average over %d frames: liquid %.2f ms, gas %.2f ms, light %.2f ms, march %.2f ms, total %.2f ms\n",
                    counted, sumSim / counted, sumGas / counted, sumLight / counted, sumMarch / counted,
                    (sumSim + sumGas + sumLight + sumMarch + sumAudio) / counted);
        std::printf("Sound probe (reverb rays, bounces, ways round corners): average %.3f ms, worst %.3f ms\n",
                    sumAudio / counted, maxAudio);
    }
    if (settled > 0) {
        std::printf("After light settled (%d frames): liquid %.2f ms, gas %.2f ms, light %.2f ms, march %.2f ms, "
                    "total %.2f ms\n",
                    settled, settledSim / settled, settledGas / settled, settledLight / settled,
                    settledMarch / settled, (settledSim + settledGas + settledLight + settledMarch) / settled);
    }
    if (!o.screenshot.empty()) {
        engine.saveScreenshot(o.screenshot);
        std::printf("Saved %s\n", o.screenshot.c_str());
        // Extra views: one more frame each, with no flow tick, so they show
        // the same moment.
        const std::string stem = o.screenshot.substr(0, o.screenshot.rfind('.'));
        for (size_t i = 0; i < o.extraCameras.size(); ++i) {
            const auto& c = o.extraCameras[i];
            cam.x = c[0];
            cam.y = c[1];
            cam.z = c[2];
            cam.yaw = c[3] * 3.14159265f / 180.0f;
            cam.pitch = c[4] * 3.14159265f / 180.0f;
            VK_CHECK(vkResetCommandBuffer(cmd, 0));
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
            engine.setSpots(avatar.spots(cam, engine.voxelSize(), fx.lamp, 0.0f, true));
            engine.recordFrame(cmd, 0,
                               toCameraState(cam, engine.voxelSize(), config.renderWidth, config.renderHeight, fx),
                               float(o.frames) / 30.0f, 0);
            VK_CHECK(vkEndCommandBuffer(cmd));
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &cmd;
            VK_CHECK(vkQueueSubmit(gpu.queue(), 1, &submit, fence));
            gpu.waitFence(fence, "headless screenshot frame");
            VK_CHECK(vkResetFences(gpu.device(), 1, &fence));
            const std::string path = stem + "_" + std::to_string(i + 1) + ".ppm";
            engine.saveScreenshot(path);
            std::printf("Saved %s\n", path.c_str());
        }
    }
    vkDestroyFence(gpu.device(), fence, nullptr);
    return 0;
}

int runWindowed(const Options& o) {
    SDL_Window* window = SDL_CreateWindow("Flow Voxel Engine", int(o.width), int(o.height),
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (window == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 1;
    }

    int pixelW = 0, pixelH = 0;
    SDL_GetWindowSizeInPixels(window, &pixelW, &pixelH);

    auto gpu = std::make_unique<Gpu>(window, o.validation);
    auto swapchain = std::make_unique<Swapchain>(*gpu, uint32_t(pixelW), uint32_t(pixelH), o.vsync);

    auto renderSize = [&](VkExtent2D e) {
        return VkExtent2D{std::max(8u, uint32_t(float(e.width) * o.renderScale)),
                          std::max(8u, uint32_t(float(e.height) * o.renderScale))};
    };
    VkExtent2D render = renderSize(swapchain->extent());

    // The loading screen shows from here until the light has settled, so the
    // window is never black while the engine starts.
    const uint64_t openedAt = SDL_GetPerformanceCounter();
    auto loading = std::make_unique<LoadingScreen>(*gpu, shaderDirectory(), loadingVideoPath());
    loading->setTitle("FLOW VOXEL ENGINE", o.world == 1 ? "THE JUNGLE SINKHOLE" : "THE CAVES");
    loading->setStatus("STARTING UP", "", 0.0f);
    auto presenter = std::make_unique<LoadingPresenter>(*gpu, *swapchain, *loading, window);
    presenter->pump(true);

    EngineConfig config;
    config.voxelSize = o.voxelCm / 100.0f;
    config.extent = o.extentM;
    config.height = o.heightM;
    applyWorld(config, o);
    config.renderWidth = render.width;
    config.renderHeight = render.height;
    config.shaderDir = shaderDirectory();
    config.lightIterations = o.lightIterations;
    config.lightConvergeSteps = o.lightConverge;
    config.springBrickBudget = uint32_t(std::max(0, o.springBudget));
    config.lightWindowCells = std::max(8, int(o.lightWindowM / (o.voxelCm / 100.0f) / 4.0f));
    config.plantSpeed = o.plantSpeed;
    config.streamChunksPerFrame = o.streamChunks;
    config.onLoadProgress = [&](LoadStep step, int done, int total) {
        reportLoad(*loading, o, step, done, total);
        presenter->pump();
    };
    auto engine = std::make_unique<Engine>(*gpu, config);
    printWorld(*gpu, *engine, o);

    FlyCamera cam;
    startWorld(cam, *engine, o);
    loading->setStatus("OPENING SOUND", "", kLoadSound);
    presenter->pump(true);

    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = gpu->commandPool();
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    // Two frames in flight: the CPU records frame N+1 while the GPU runs frame N.
    // Engine passes share one queue, so submission order keeps their data in step.
    constexpr uint32_t kSlots = Engine::kFramesInFlight;
    alloc.commandBufferCount = kSlots;
    VkCommandBuffer cmds[kSlots] = {};
    VK_CHECK(vkAllocateCommandBuffers(gpu->device(), &alloc, cmds));
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFence fences[kSlots] = {};
    VkSemaphore imageAvailables[kSlots] = {};
    for (uint32_t i = 0; i < kSlots; ++i) {
        VK_CHECK(vkCreateFence(gpu->device(), &fenceInfo, nullptr, &fences[i]));
        VK_CHECK(vkCreateSemaphore(gpu->device(), &semInfo, nullptr, &imageAvailables[i]));
    }
    uint32_t slot = 0;

    SDL_SetWindowRelativeMouseMode(window, true);
    bool mouseCaptured = true;
    ViewEffects fx;
    fx.microM = o.microM;
    fx.sonarRange = o.sonarRangeM;
    fx.gasFog = !o.noFog;
    fx.sonarXray = !o.noXray;
    fx.horror = !o.classic;
    fx.noDust = o.noDust;
    fx.noMotes = o.noMotes;
    fx.abB = o.abB;
    fx.prepass = o.prepass;
    fx.bounce = !o.noBounce;
    const float microOn = o.microM;
    // A/B testing: the march's GPU time, smoothed, for each variant (F4).
    double abMarchMs[2] = {0.0, 0.0};
    bool showStats = true;
    bool fullscreen = false;
    bool running = true;
    bool needResize = true;  // the window may have changed size while loading
    Tools tools(engine->voxelSize());
    // 5.1 when asked for, or (auto) when the sound device runs 6 or more
    // channels (Windows: Sound settings, speaker setup 5.1).
    const int deviceChannels = audio::defaultDeviceChannels();
    const audio::Layout layout =
        o.speakers == "5.1" || (o.speakers == "auto" && deviceChannels >= 6) ? audio::Layout::Surround51
                                                                             : audio::Layout::Stereo;
    std::printf("Sound: %s (the device has %d channels)\n", audio::layoutName(layout), deviceChannels);
    audio::AudioMixer mixer(48000.0f, layout);
    Soundscape soundscape(mixer, engine->voxelSize());
    audio::AudioOutput speaker;
    speaker.open(mixer);
    speaker.setMuted(o.mute);
    // From here the game's own loop runs; the loading screen stays in front
    // of it while the light spreads (lava, daylight), then fades out.
    engine->setLoadProgress(nullptr);
    loading->setStatus("SETTLING LIGHT", "LAVA, DAYLIGHT AND BEACONS SPREAD THEIR LIGHT THROUGH THE CAVES", kLoadLight);
    presenter.reset();
    bool loadingPhase = true;
    int loadingFrames = 0;
    int lightStepsAtStart = -1;
    double fadeStarted = -1.0;
    const uint64_t loadingStart = SDL_GetPerformanceCounter();
    const double loadSeconds = double(loadingStart - openedAt) / double(SDL_GetPerformanceFrequency());
    bool sonarPinged = false;
    bool saveRequested = false, loadRequested = false;
    MapViewState map;
    std::string worldMessage;  // shown on the overlay for a few seconds
    uint64_t worldMessageUntil = 0;
    bool usePressed = false;
    bool detonatePressed = false;
    // On foot by default; the vehicle waits a few metres ahead once the
    // collision box around the player has arrived.
    Avatar avatar;
    avatar.startWalking(cam);
    // Spores in the lungs; choking puts the player back where they started.
    Lungs lungs;
    const FlyCamera spawnCam = cam;
    bool breathText = false;
    Creatures creatures;
    placeModels(creatures, *engine, o, cam);
    Ecology ecology(engine->voxelSize());
    ecology.enabled = o.ecology;
    ecology.tuning.plantSpeed = float(o.plantSpeed);
    ecology.tuning.timeScale = o.ecoSpeed;
    if (o.ecology) {
        std::string error;
        if (!ecology.init(*engine, error)) {
            std::fprintf(stderr, "Cave creatures: %s\n", error.c_str());
            ecology.enabled = false;
        }
    }
    int nextTestModel = 0;
    std::map<std::string, int> loadedModels;  // model file -> its index in creatures
    bool placeModelPressed = false;
    bool placeVehicle = true;
    bool enterPressed = false, bringPressed = false, flyPressed = false;
    float drillAim = 0.0f;  // mouse Y while driving, radians

    FrameTimer timer;
    const uint64_t freq = SDL_GetPerformanceFrequency();
    const uint64_t start = SDL_GetPerformanceCounter();
    uint64_t prev = start;
    uint64_t lastTitle = start;
    double simAccumulator = 0.0;
    const double simStep = 1.0 / 30.0;

    while (running) {
        FVE_ZONE("Frame");
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (loadingPhase && e.type != SDL_EVENT_QUIT && e.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
                !(e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) {
                continue;  // no controls behind the loading screen
            }
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: needResize = true; break;
            case SDL_EVENT_MOUSE_MOTION:
                if (mouseCaptured && map.open) {
                    map.yaw += e.motion.xrel * 0.004f;
                    map.pitch = std::clamp(map.pitch - e.motion.yrel * 0.004f, -1.55f, 1.2f);
                } else if (mouseCaptured && avatar.mode == Avatar::Mode::Drive) {
                    avatar.viewYaw = std::clamp(avatar.viewYaw + e.motion.xrel * 0.0025f, -2.6f, 2.6f);
                    drillAim -= e.motion.yrel * 0.0025f;
                } else if (mouseCaptured) {
                    cam.look(e.motion.xrel, e.motion.yrel, 0.0025f);
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (map.open) {
                    map.distance = std::clamp(map.distance * std::pow(0.88f, e.wheel.y), 20.0f, 1200.0f);
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (!mouseCaptured) {
                    mouseCaptured = true;
                    SDL_SetWindowRelativeMouseMode(window, true);
                } else if (e.button.button == SDL_BUTTON_LEFT) {
                    usePressed = true;
                } else if (e.button.button == SDL_BUTTON_RIGHT) {
                    detonatePressed = true;
                }
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_ESCAPE) running = false;
                if (e.key.key == SDLK_L) fx.lamp = !fx.lamp;
                if (e.key.key == SDLK_1) tools.select(Tools::Tool::Pickaxe);
                if (e.key.key == SDLK_2) tools.select(Tools::Tool::Drill);
                if (e.key.key == SDLK_3) tools.select(Tools::Tool::Charge);
                if (e.key.key == SDLK_4) tools.select(Tools::Tool::Beacon);
                if (e.key.key == SDLK_5) tools.select(Tools::Tool::BigCharge);
                if (e.key.key == SDLK_6) tools.select(Tools::Tool::Scraper);
                if (e.key.key == SDLK_X) detonatePressed = true;
                if (e.key.key == SDLK_G) fx.gasFog = !fx.gasFog;
                if (e.key.key == SDLK_M) fx.microM = fx.microM > 0.0f ? 0.0f : (microOn > 0.0f ? microOn : 12.0f);
                if (e.key.key == SDLK_Q) {
                    fx.sonarOrigin[0] = cam.x;
                    fx.sonarOrigin[1] = cam.y;
                    fx.sonarOrigin[2] = cam.z;
                    fx.sonarRadius = 0.01f;
                    sonarPinged = true;
                }
                if (e.key.key == SDLK_F2) speaker.setMuted(!speaker.muted());
                if (e.key.key == SDLK_F3) fx.horror = !fx.horror;
                if (e.key.key == SDLK_F4) fx.abB = !fx.abB;
                if (e.key.key == SDLK_F5) saveRequested = true;
                if (e.key.key == SDLK_F6) fx.prepass = !fx.prepass;
                if (e.key.key == SDLK_F8) fx.bounce = !fx.bounce;
                if (e.key.key == SDLK_N) map.open = !map.open;
                if (e.key.key == SDLK_LEFTBRACKET) map.cutAbove = std::max(-200.0f, map.cutAbove - 10.0f);
                if (e.key.key == SDLK_RIGHTBRACKET) map.cutAbove = std::min(400.0f, map.cutAbove + 10.0f);
                if (e.key.key == SDLK_F9) loadRequested = true;
                if (e.key.key == SDLK_E) enterPressed = true;
                if (e.key.key == SDLK_V) bringPressed = true;
                if (e.key.key == SDLK_K) placeModelPressed = true;
                if (e.key.key == SDLK_F) flyPressed = true;
                if (e.key.key == SDLK_F1) {
                    showStats = !showStats;
                    if (!showStats) engine->setOverlayText({});
                }
                if (e.key.key == SDLK_F11) {
                    fullscreen = !fullscreen;
                    SDL_SetWindowFullscreen(window, fullscreen);
                }
                if (e.key.key == SDLK_TAB) {
                    mouseCaptured = !mouseCaptured;
                    SDL_SetWindowRelativeMouseMode(window, mouseCaptured);
                }
                break;
            default: break;
            }
        }

        const uint64_t now = SDL_GetPerformanceCounter();
        const double dt = std::min(0.1, double(now - prev) / double(freq));
        prev = now;

        const bool* keys = SDL_GetKeyboardState(nullptr);
        keepInMap(cam, *engine, o);
        // Moving stops while the map is open; the world carries on.
        engine->setMapView(map);
        {
            const float vs = engine->voxelSize();
            const Nearby& near = engine->nearby();
            const float k = map.open || loadingPhase || lungs.choking() ? 0.0f : 1.0f;
            const float fwd = k * float(keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S]);
            const float side = k * float(keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A]);
            if (flyPressed && avatar.mode != Avatar::Mode::Drive) {
                if (avatar.mode == Avatar::Mode::Fly) {
                    avatar.startWalking(cam);
                } else {
                    avatar.mode = Avatar::Mode::Fly;
                }
            }
            if (near.valid && (placeVehicle || bringPressed) && avatar.mode != Avatar::Mode::Drive) {
                avatar.bringVehicleClear(cam, near, vs, 5.0f);
                placeVehicle = false;
            }
            if (enterPressed) {
                if (avatar.mode == Avatar::Mode::Drive) {
                    avatar.exitVehicle(near, vs);
                    cam.yaw = avatar.vehicle.yaw;
                    cam.pitch = 0.0f;
                } else if (avatar.vehiclePlaced && avatar.vehicleDistance(cam) < 4.5f) {
                    avatar.enterVehicle();
                    drillAim = avatar.vehicle.drillPitch;
                } else {
                    worldMessage = avatar.vehiclePlaced ? "TOO FAR FROM THE VEHICLE   V CALLS IT" : "NO VEHICLE YET";
                    worldMessageUntil = now + freq * 2;
                }
            }
            flyPressed = enterPressed = bringPressed = false;
            if (avatar.mode == Avatar::Mode::Fly) {
                const float speed = (keys[SDL_SCANCODE_LSHIFT] ? 24.0f : 6.0f) * float(dt);
                cam.move(speed * fwd, speed * side, k * speed * float(keys[SDL_SCANCODE_SPACE] - keys[SDL_SCANCODE_C]));
            } else if (avatar.mode == Avatar::Mode::Walk) {
                PlayerInput pi;
                pi.forward = fwd;
                pi.strafe = side;
                pi.jump = k > 0.0f && keys[SDL_SCANCODE_SPACE];
                pi.down = k > 0.0f && keys[SDL_SCANCODE_C];
                pi.sprint = keys[SDL_SCANCODE_LSHIFT];
                pi.yaw = cam.yaw;
                updatePlayer(avatar.player, pi, near, vs, float(dt));
            } else {
                VehicleInput vi;
                vi.throttle = fwd;
                vi.steer = side;
                vi.drill = k > 0.0f && mouseCaptured &&
                           (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
                drillAim = std::clamp(drillAim, -0.6f, 0.45f);
                vi.pitchRate = (drillAim - avatar.vehicle.drillPitch) / std::max(float(dt), 1e-3f);
                vi.pitchRate = std::clamp(vi.pitchRate, -1.2f, 1.2f);
                if (updateVehicle(avatar.vehicle, vi, *engine, vs, float(dt))) {
                    float at[3];
                    drillPoint(avatar.vehicle, at);
                    tools.vehicleBite(at);
                }
            }
            tools.setVehicleDrilling(avatar.mode == Avatar::Mode::Drive && avatar.vehicle.drilling);
            avatar.placeCamera(cam, near, vs, float(dt));
            float centre[3];
            avatar.nearbyCentre(cam, vs, centre);
            engine->setNearbyCentre(centre);
            engine->setVehicle(avatar.view(vs, true));
            if (placeModelPressed) {
                // The test models and the editor's in turn, 2.5 m ahead, facing the player.
                placeModelPressed = false;
                const std::vector<std::string> placeable = placeableModels();
                const std::string path = placeable[size_t(nextTestModel) % placeable.size()];
                int id = -1;
                if (const auto found = loadedModels.find(path); found != loadedModels.end()) id = found->second;
                std::string error;
                if (id < 0) {
                    id = creatures.load(*engine, path, error);
                    if (id >= 0) loadedModels[path] = id;
                }
                if (id >= 0) {
                    const float at[3] = {cam.x + std::sin(cam.yaw) * 2.5f, cam.y - 1.65f, cam.z + std::cos(cam.yaw) * 2.5f};
                    creatures.spawn(id, at, cam.yaw + 3.14159265f);
                } else {
                    std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
                }
                ++nextTestModel;
            }
            const float camPos[3] = {cam.x, cam.y, cam.z};
            creatures.update(*engine, float(dt), float(double(now - start) / double(freq)), camPos);
        }
        if (fx.sonarRadius > 0.0f) {
            fx.sonarRadius += kSonarSpeed * float(dt);
            if (fx.sonarRadius > fx.sonarRange * 1.4f) fx.sonarRadius = 0.0f;
        }

        simAccumulator += dt;
        int ticks = 0;
        while (simAccumulator >= simStep && ticks < 2) {
            simAccumulator -= simStep;
            ++ticks;
        }
        if (ticks == 2) simAccumulator = 0.0;  // drop backlog rather than spiral

        VkCommandBuffer cmd = cmds[slot];
        VkFence fence = fences[slot];
        VkSemaphore imageAvailable = imageAvailables[slot];
        gpu->waitFence(fence, "frame in flight");
        engine->collectStats(slot);

        // Breathing: the air at the head, read back a frame or two ago.
        {
            const float vs = engine->voxelSize();
            if (!loadingPhase) lungs.update(engine->air(), avatar.mode == Avatar::Mode::Drive, float(dt));
            if (lungs.comeRound()) {
                cam = spawnCam;
                if (avatar.mode == Avatar::Mode::Drive) avatar.exitVehicle(engine->nearby(), vs);
                avatar.startWalking(cam);
                tools.clearCharges();
                worldMessage = "YOU CAME ROUND WHERE YOU STARTED";
                worldMessageUntil = now + freq * 4;
            }
            engine->setBreath(lungs.view());
            const float head[3] = {cam.x / vs, cam.y / vs, cam.z / vs};
            engine->setAirProbe(head);
            // Without the stats overlay, the warning (or the message) alone.
            if (!showStats) {
                std::string line = lungs.warning();
                if (line.empty() && now < worldMessageUntil) line = worldMessage;
                if (!line.empty()) {
                    engine->setOverlayText({line});
                    breathText = true;
                } else if (breathText) {
                    engine->setOverlayText({});
                    breathText = false;
                }
            }
        }

        if (saveRequested || loadRequested) {
            // Both wait for the GPU; loading rebuilds the window around the saved player.
            std::string error;
            if (saveRequested) {
                worldMessage = engine->saveWorld(o.saveFile, playerBytes(cam), error)
                                   ? "SAVED " + std::to_string(engine->stats().storedChunks) + " CHANGED CHUNKS TO " + o.saveFile
                                   : "SAVE FAILED: " + error;
            } else {
                std::vector<uint8_t> player;
                if (engine->loadWorld(o.saveFile, player, error)) {
                    readPlayer(player, cam);
                    tools.clearCharges();
                    if (avatar.mode != Avatar::Mode::Fly) avatar.startWalking(cam);
                    placeVehicle = true;
                    worldMessage = "LOADED " + o.saveFile;
                } else {
                    worldMessage = "LOAD FAILED: " + error;
                }
            }
            std::printf("%s\n", worldMessage.c_str());
            worldMessageUntil = now + freq * 4;
            saveRequested = loadRequested = false;
        }

        {
            const double nowSeconds = double(now - start) / double(freq);
            const bool held = mouseCaptured && (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
            const bool onFoot = avatar.mode != Avatar::Mode::Drive;
            if (detonatePressed) tools.detonateAll(nowSeconds);
            tools.update(*engine, nowSeconds, float(dt), held && onFoot, usePressed && mouseCaptured && onFoot);
            usePressed = false;
            detonatePressed = false;
            if (!loadingPhase) {
                ecology.update(*engine, creatures.views(), ecologyPlayer(cam, avatar, fx.lamp), tools.soundEvents(),
                               float(dt), float(nowSeconds));
                applyShove(ecology, avatar);
                playEcologySounds(ecology, &soundscape);
            }
            soundscape.update(*engine, tools, listenerOf(cam), float(dt), sonarPinged);
            sonarPinged = false;
        }

        if (needResize) {
            SDL_GetWindowSizeInPixels(window, &pixelW, &pixelH);
            if (pixelW == 0 || pixelH == 0) {
                SDL_Delay(16);
                continue;
            }
            swapchain->recreate(uint32_t(pixelW), uint32_t(pixelH));
            render = renderSize(swapchain->extent());
            engine->resizeOutput(render.width, render.height);
            needResize = false;
        }

        uint32_t imageIndex = 0;
        VkResult acquire = vkAcquireNextImageKHR(gpu->device(), swapchain->handle(), UINT64_MAX, imageAvailable,
                                                 VK_NULL_HANDLE, &imageIndex);
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            needResize = true;
            continue;
        }
        if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
            VK_CHECK(acquire);
        }
        VK_CHECK(vkResetFences(gpu->device(), 1, &fence));

        VK_CHECK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(cmd, &begin));

        const float time = float(double(now - start) / double(freq));
        engine->setSpots(lampDimmed(avatar.spots(cam, engine->voxelSize(), fx.lamp, float(dt), false), avatar, fx.lamp,
                                    ecology.lampLevel()));
        {
            // A cough shakes the view a little.
            FlyCamera view = cam;
            const float c = lungs.view().cough;
            view.pitch += c * 0.035f * std::sin(time * 37.0f);
            view.yaw += c * 0.015f * std::sin(time * 23.0f + 1.0f);
            engine->recordFrame(cmd, slot, toCameraState(view, engine->voxelSize(), render.width, render.height, fx),
                                time, ticks);
        }

        if (loadingPhase) {
            // Until the light has settled (or a few seconds have gone), the
            // loading screen is drawn instead of the game, then fades to black.
            const double since = double(now - loadingStart) / double(freq);
            const FrameStats& ls = engine->stats();
            ++loadingFrames;
            if (loadingFrames > 2) {
                if (lightStepsAtStart < 0 && ls.lightStepsLeft > 0) lightStepsAtStart = ls.lightStepsLeft;
                const float settled = lightStepsAtStart > 0
                                          ? 1.0f - float(ls.lightStepsLeft) / float(lightStepsAtStart)
                                          : 1.0f;
                loading->setStatus("SETTLING LIGHT",
                                   "LAVA, DAYLIGHT AND BEACONS SPREAD THEIR LIGHT THROUGH THE CAVES",
                                   kLoadLight + (1.0f - kLoadLight) * std::clamp(settled, 0.0f, 1.0f));
                const bool ready = (ls.lightStepsLeft == 0 && ls.pendingChunks == 0) || since > 6.0;
                if (ready && fadeStarted < 0.0) {
                    loading->setStatus("READY", "", 1.0f);
                    fadeStarted = since;
                }
            }
            if (fadeStarted >= 0.0) loading->setFade(float(std::min(1.0, (since - fadeStarted) / 0.35)));
            loading->record(cmd, slot, swapchain->extent().width, swapchain->extent().height,
                            double(now - start) / double(freq));
        }
        VkImage target = swapchain->image(imageIndex);
        imageLayoutBarrier(cmd, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {int32_t(render.width), int32_t(render.height), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {int32_t(swapchain->extent().width), int32_t(swapchain->extent().height), 1};
        if (loadingPhase) {
            blit.srcOffsets[1] = blit.dstOffsets[1];
            vkCmdBlitImage(cmd, loading->output().image, VK_IMAGE_LAYOUT_GENERAL, target,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        } else {
            vkCmdBlitImage(cmd, engine->output().image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        }
        imageLayoutBarrier(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
        VK_CHECK(vkEndCommandBuffer(cmd));

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSemaphore renderDone = swapchain->renderFinished(imageIndex);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &imageAvailable;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &renderDone;
        VK_CHECK(vkQueueSubmit(gpu->queue(), 1, &submit, fence));

        VkSwapchainKHR sc = swapchain->handle();
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &renderDone;
        present.swapchainCount = 1;
        present.pSwapchains = &sc;
        present.pImageIndices = &imageIndex;
        VkResult presented = vkQueuePresentKHR(gpu->queue(), &present);
        slot = (slot + 1) % kSlots;
        if (loadingPhase && fadeStarted >= 0.0 &&
            double(now - loadingStart) / double(freq) - fadeStarted >= 0.35) {
            loadingPhase = false;
            loading.reset();  // waits for the GPU once
            std::printf("Loaded in %.1f s\n", double(now - start) / double(freq) + loadSeconds);
        }
        if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
            needResize = true;
        } else if (presented != VK_SUCCESS) {
            VK_CHECK(presented);
        }

        timer.tick(now, freq);
        {
            const double m = engine->stats().marchMs;
            double& avg = abMarchMs[fx.abB ? 1 : 0];
            if (m > 0.0) avg = avg > 0.0 ? avg * 0.97 + m * 0.03 : m;
        }
        if (now - lastTitle > freq / 2) {
            const FrameStats& s = engine->stats();
            char title[256];
            std::snprintf(title, sizeof(title),
                          "FVE | %.0f fps | frame %.2f ms (worst %.2f) | GPU liquid %.2f gas %.2f light %.2f march %.2f "
                          "| %u bricks %u gas tiles | %ux%u %s",
                          1000.0 / std::max(0.001, timer.averageMs()), timer.averageMs(), timer.worstMs(), s.simMs,
                          s.gasMs, s.lightMs, s.marchMs, s.activeBricks, s.activeGasTiles, render.width, render.height,
                          swapchain->presentModeName());
            SDL_SetWindowTitle(window, title);

            if (showStats) {
                char l1[128], l2[128], l3[128], l4[128], l5[192];
                std::snprintf(l1, sizeof(l1), "%.0f FPS   FRAME %.2f MS   WORST %.2f MS   F4 A/B: %c  MARCH A %.2f  B %.2f",
                              1000.0 / std::max(0.001, timer.averageMs()), timer.averageMs(), timer.worstMs(),
                              fx.abB ? 'B' : 'A', abMarchMs[0], abMarchMs[1]);
                std::snprintf(l2, sizeof(l2), "GPU MS   LIQUID/TICK %.2f  GAS/TICK %.2f  LIGHT %.2f (BOUNCE %.2f)  MARCH %.2f  TOTAL %.2f",
                              s.simMs, s.gasMs, s.lightMs, s.bounceMs, s.marchMs, s.gpuTotalMs);
                char lightState[32];
                if (s.lightStepsLeft > 0) {
                    std::snprintf(lightState, sizeof(lightState), "LIGHT SETTLING %d", s.lightStepsLeft);
                } else {
                    std::snprintf(lightState, sizeof(lightState), s.lightWindow ? "LIGHT NEAR" : "LIGHT SETTLED");
                }
                std::snprintf(l3, sizeof(l3), "AWAKE: LIQUID BRICKS %u  GAS TILES %u  BURNING %u   %s   %uX%u %s",
                              s.activeBricks, s.activeGasTiles, s.fireTiles, lightState, render.width, render.height,
                              swapchain->presentModeName());
                std::snprintf(l4, sizeof(l4), "Q SONAR  M MICRO %s  G GAS %s  L LAMP  F3 DARK %s  F2 SOUND %s  F1 STATS  F11 FULLSCREEN  TAB MOUSE  ESC QUIT",
                              fx.microM > 0.0f ? "ON" : "OFF", fx.gasFog ? "ON" : "OFF", fx.horror ? "ON" : "OFF",
                              speaker.isOpen() ? (speaker.muted() ? "OFF" : "ON") : "NONE");
                const PickResult& pick = engine->pick();
                char aim[48] = "NOTHING";
                if (pick.valid) {
                    std::snprintf(aim, sizeof(aim), "%.1f M", pick.distance * engine->voxelSize());
                }
                if (avatar.mode == Avatar::Mode::Drive) {
                    std::snprintf(l5, sizeof(l5), "DRIVING %.1f M/S   W/S THROTTLE  A/D STEER  MOUSE LOOK/AIM  LMB DRILL  E GET OUT",
                                  std::abs(avatar.vehicle.speed));
                } else {
                    std::snprintf(l5, sizeof(l5), "%s  %s  AIM %s  CHARGES %zu  1-6 TOOL  LMB USE  X BLAST  E DRIVE  V CALL  F %s",
                                  avatar.mode == Avatar::Mode::Fly ? "FLYING" : "ON FOOT", tools.toolName(), aim,
                                  tools.chargeCount(), avatar.mode == Avatar::Mode::Fly ? "WALK" : "FLY");
                }
                char l6[128];
                if (map.open) {
                    std::snprintf(l6, sizeof(l6), "SONAR MAP   MOUSE TURN  WHEEL ZOOM  [ ] CUT %.0f M ABOVE YOU   Q PULSE  N CLOSE   %zu CHUNKS MAPPED AWAY",
                                  map.cutAbove * engine->voxelSize(), s.mappedChunks);
                } else if (lungs.warning()[0] != '\0') {
                    std::snprintf(l6, sizeof(l6), "%s   LUNGS %.0f%%  HEALTH %.0f%%", lungs.warning(), lungs.load() * 100.0f,
                                  lungs.health() * 100.0f);
                } else if (now < worldMessageUntil) {
                    std::snprintf(l6, sizeof(l6), "%s", worldMessage.c_str());
                } else {
                    std::snprintf(l6, sizeof(l6), "AT %.0f %.0f %.0f M   WINDOW MOVES %u (%.2f MS)   CHANGED CHUNKS %zu (%.0f KB)   F5 SAVE  F9 LOAD",
                                  cam.x, cam.y, cam.z, s.windowMoves, s.streamMs, s.storedChunks,
                                  double(s.storedBytes) / 1024.0);
                }
                std::string l7 = ecology.enabled ? ecology.describe() : std::string("ecology: off");
                engine->setOverlayText({l1, l2, l3, l4, l5, l6, l7});
            }
            timer.resetWindow();
            lastTitle = now;
        }
        FVE_FRAME_MARK();
    }

    vkDeviceWaitIdle(gpu->device());
    for (uint32_t i = 0; i < kSlots; ++i) {
        vkDestroySemaphore(gpu->device(), imageAvailables[i], nullptr);
        vkDestroyFence(gpu->device(), fences[i], nullptr);
    }
    loading.reset();
    engine.reset();
    swapchain.reset();
    gpu.reset();
    SDL_DestroyWindow(window);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    installCrashReporter();
    const Options options = parseOptions(argc, argv);
    if (!options.modelCheck.empty()) return checkModel(options);
    if (!SDL_Init(options.headless ? 0 : SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    int result = 1;
    try {
        if (options.editor) {
            EditorOptions e;
            e.headless = options.headless;
            e.validation = options.validation;
            e.vsync = true;  // an editor has no need for more frames than the screen shows
            e.width = options.width;
            e.height = options.height;
            e.open = options.editPath;
            e.testDir = options.editorTestDir;
            result = runEditor(e);
        } else {
            result = options.headless ? runHeadless(options) : runWindowed(options);
        }
    } catch (const LoadCancelled&) {
        result = 0;  // the window was closed while loading
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Fatal: %s\n", ex.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Flow Voxel Engine", ex.what(), nullptr);
    }
    SDL_Quit();
    return result;
}
