// PoseHook.h (0.5.6)
// Where OMR touches a running animation: the engine's copy of an animation graph's FINAL pose into the actor's skeleton nodes. Every clip, blend, layer and
// behavior modifier has run; (pose, &BShkbAnimationGraph::boneNodes, count) holds local transforms, pose bone i = skeleton bone i. For an attached actor a
// copy of the pose goes through Motion::Solve and the copy is passed on. The graph, its state and the clip are never changed.
// Call sites are known for the game versions PoseHook.cpp names; each is checked before it is hooked. Another plugin that hooks the same calls (Procedural
// Furniture Animations does) is called after this one, or before. Animation threads.
//
// OMR's own copy of the file of the same name in Procedural Furniture Animations 0.1.36 (same author, GPL-3.0-or-later), without its clip names.
#pragma once

#include "omr/motion/Rig.h"

namespace OMR::PoseHook
{
    inline constexpr int kSlots = 10;

    // kDataLoaded. False (logged) when the game is not one the call sites are known for: nothing is hooked then.
    bool Install();
    [[nodiscard]] bool Installed();

    // ── main thread ──
    // Starts passing a_slot's poses through the solver. a_bones: &graph->boneNodes.
    void Attach(int a_slot, std::uintptr_t a_bones, const Motion::Skeleton& a_skeleton);
    void Detach(int a_slot);   // the next pose of that actor is the graph's own
    void SetCommand(int a_slot, const Motion::Command& a_command);
    [[nodiscard]] Motion::Feedback GetFeedback(int a_slot);

    struct Counters
    {
        std::uint32_t poses = 0;       // final poses of this actor seen
        std::uint32_t shortPoses = 0;  // of them: fewer bones than the solver needs, passed on untouched
        std::int32_t  lastCount = 0;   // bones in the last pose
    };
    [[nodiscard]] Counters GetCounters(int a_slot);
}
