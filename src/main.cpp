// Phase 0 entry point: opens a Vulkan-capable window and reports frame time
// against the 120 fps budget. Rendering and simulation arrive in later steps
// (see docs/phase0.md).

#include <SDL3/SDL.h>
#include <tracy/Tracy.hpp>

#include <cstdio>

#include "frame_timer.h"

int main(int, char**) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow("Flow Voxel Engine (Phase 0)", 2560, 1440,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    FrameTimer timer;
    const uint64_t freq = SDL_GetPerformanceFrequency();
    uint64_t lastTitleUpdate = SDL_GetPerformanceCounter();
    bool running = true;

    while (running) {
        ZoneScopedN("Frame");

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
                running = false;
            }
        }

        // TODO(phase 0): Vulkan device and swapchain, brick ray march, lava light, water sim.

        const uint64_t now = SDL_GetPerformanceCounter();
        timer.tick(now, freq);

        if (now - lastTitleUpdate > freq / 2) {
            char title[160];
            std::snprintf(title, sizeof(title),
                          "Flow Voxel Engine (Phase 0) | %.2f ms avg | %.2f ms worst | %llu over %.1f ms budget",
                          timer.averageMs(), timer.worstMs(),
                          static_cast<unsigned long long>(timer.framesOverBudget()), FrameTimer::kBudgetMs);
            SDL_SetWindowTitle(window, title);
            timer.resetWindow();
            lastTitleUpdate = now;
        }

        FrameMark;
    }

    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
