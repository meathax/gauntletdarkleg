// SPDX-License-Identifier: BSD-3-Clause
// New performances for the fitted heroes, display only.
//
// The arcade runs the fight on its own clips: which clip plays, how long it lasts and when a blow lands stay exactly as they
// are. This class shows a different body motion in their place. Files made by tools/hero_studio/next/motion/export.py hold,
// for every class, long acts (a combo with its wind-up and recovery, a walk cycle, a fall ...), the marks in them (go, hit,
// end) and which arcade clip shows which part. The strike of an act arrives when the arcade's strike clip ends; what is left of
// the act goes on after the arcade is back in READY, until something else starts. Changes from act to act are smoothed by
// letting the difference of the two poses fade out, planted feet stay where they stand, and the steps follow the ground the
// hero really covers.
//
// The result is a set of local matrices for the nodes of the hero's tree. SceneCapture and the select screen put them in the
// place of the ones the arcade's animation wrote, so that everything hanging on the body follows. Guest RAM is only read.
#pragma once

#include "scene_capture.h"

#include <filesystem>
#include <memory>

namespace gdl::scene {

struct HeroClock {              // the arcade's animation state of one hero
    int seq = -1;
    float frame = 0, frames = 1;
    float tick = 1 / 30.f;      // seconds a frame lasts (AnimState rate / 30: the "fps" of a clip is really its frame time)
    float now = 0, start = 0, blend_end = 0;
};

struct HeroTree {               // the nodes of one hero, in the order of the animation file
    uint32_t root = 0;          // the player's node; the tree hangs below it
    const uint32_t* nodes = nullptr;
    unsigned count = 0;
    int cls = -1, colour = -1;  // colour: 0 yellow, 1 blue, 2 red, 3 green
    uint32_t weapon = 0;        // what the hand holds, a node of its own below it
};

class HeroPerformer : public BodyMotion {
public:
    HeroPerformer();
    ~HeroPerformer() override;

    // Folder of the <class>.gdp files; a class without one keeps the arcade's animation, but no hand is bent as no wrist bends
    // (hero_wrist.inl). Empty: off. From any thread.
    void open(const std::filesystem::path& folder);
    bool enabled() const;
    // Bits of the players who keep the arcade's animation (first person).
    void set_arcade(unsigned players) { arcade_ = players; }

    // All four players of the game.
    void step(const GuestRam& ram) override;
    // One hero from elsewhere (the select screen). `clip` names the sequence of an index. False: the arcade's clip, though local_of may
    // still have a hand.
    bool play(const GuestRam& ram, unsigned slot, const HeroTree& tree, const HeroClock& clock, const char* clip);
    void begin();               // forget the matrices of the last step
    void reset();               // cut: no memory of earlier poses

    const Mat34* local_of(uint32_t node) const override;
    unsigned active() const override;           // bits of the slots with a performance

    // What a slot shows, for tests and pictures: "act 12.5 x1.40".
    std::string shown(unsigned slot) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    unsigned arcade_ = 0;
};

} // namespace gdl::scene
