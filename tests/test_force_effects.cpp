// The force feedback's effects: how strong they are and which way, as time goes by.
#include <cmath>
#include <cstdio>

#include "force_effects.h"

static int g_failed;
static void near_to(const char* what, float got, float wanted) {
    if (std::fabs(got - wanted) < 0.01f) return;
    std::printf("%s: %.3f, not %.3f\n", what, got, wanted);
    g_failed++;
}

int main() {
    using E = ForceEffect;
    near_to("nothing", forces_at(10).force, 0);

    // a push: to its side, for as long as it lasts, from when it is first asked for
    force_start(Force::SHOCK, {E::CONSTANT, 0.5f, 0, 0.1}, 1);
    near_to("push", forces_at(20).force, 0.5f);
    near_to("push, later", forces_at(20.09).force, 0.5f);
    near_to("push, over", forces_at(20.11).force, 0);
    force_start(Force::SCRAPE, {E::CONSTANT, 0.5f}, -1);
    near_to("from the left", forces_at(21).force, -0.5f);
    near_to("with no end", forces_at(100).force, -0.5f);
    force_start(Force::SHOCK, {E::CONSTANT, 1.0f, 0, 0.1}, -1);
    near_to("no more than all", forces_at(101).force, -1);
    force_stop_all();

    // a wave, with its start and its end
    force_start(Force::TURBO, {E::SINE, 0.5f, 1, 4, 1, 1, 1.0f, 0}, 1);
    near_to("the attack's level", forces_at(200).shake, 1);
    near_to("a quarter of a wave", forces_at(200.25).force, 0.875f);
    near_to("after the attack", forces_at(201.75).force, -0.5f);
    near_to("half of the fade", forces_at(203.5).shake, 0.25f);
    near_to("over", forces_at(204).shake, 0);

    // another period: the wave goes on from where it was
    force_change(Force::SURFACE, {E::SINE, 1.0f, 1}, 1);
    forces_at(300);
    near_to("the top", forces_at(300.25).force, 1);
    force_change(Force::SURFACE, {E::SINE, 0.5f, 4}, 1);
    near_to("half as strong", forces_at(300.25).force, 0.5f);
    near_to("and slower", forces_at(301.25).force, 0);
    force_stop(Force::SURFACE);
    near_to("stopped", forces_at(301.5).force, 0);

    force_spring(2);
    near_to("the spring", forces_at(302).spring, 1);
    force_stop_all();
    near_to("no spring", forces_at(303).spring, 0);
    if (!g_failed) std::printf("ok\n");
    return g_failed ? 1 : 0;
}
