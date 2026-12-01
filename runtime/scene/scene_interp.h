#pragma once
// Interpolation between two consecutive captured logic frames (docs/interpolation_design.md,
// sections 2 and 3). No guest code runs and guest RAM is not read here: everything comes from
// the two SceneFrames.

#include "scene_capture.h"

#include <cstdint>
#include <vector>

namespace gdl::scene {

enum CutReason : uint32_t {
    kCutCameraIndex = 1u << 0,     // g_curCamera changed
    kCutCameraMode = 1u << 1,      // camera record +0xBC changed
    kCutGameState = 1u << 2,       // 0x8021CC00 changed
    kCutFov = 1u << 3,             // hfov changed by more than fov_tolerance
    kCutWindow = 1u << 4,          // viewport / clip rectangle changed
    kCutCameraJump = 1u << 5,      // translation test
    kCutCameraTurn = 1u << 6,      // rotation test
    kCutTimeStep = 1u << 7,        // dt at its clamp (0.2 s) or more than 15 particle ticks between the captures
    kCutViewInactive = 1u << 8,    // view 0 inactive in one of the frames
    kCutNotConsecutive = 1u << 9,  // frames do not come from consecutive captures (informational unless require_consecutive)
};

enum ObjectInterp : uint8_t {
    kObjMatched = 0,       // same node and generation in A and B: transform interpolated
    kObjSwapMatched = 1,   // same node, object id changed inside the same model: transform interpolated, shape switches at 0.5
    kObjOnlyA = 2,         // drawn in A only: shown until t = 0.5 with its world matrix from A
    kObjOnlyB = 3,         // drawn in B only: shown from t = 0.5 with its world matrix from B
    kObjHeldA = 4,         // pair excluded (teleport / flip / scale): A half
    kObjHeldB = 5,         // pair excluded: B half
};

enum ExcludeReason : uint8_t { kExNone = 0, kExTeleport = 1, kExRotation = 2, kExScale = 3, kExMirror = 4 };

struct ObjectInterpInfo {
    uint8_t kind = kObjMatched;
    uint8_t reason = kExNone;
    int16_t index_a = -1, index_b = -1;   // indices into the source frames
};

struct InterpOptions {
    float fov_tolerance = 0.005f;          // relative
    float camera_jump_min = 20.0f;         // world units
    float camera_jump_ratio = 4.0f;        // times the previous camera step
    float camera_jump_unknown_prev = 200.0f; // used when no previous step is known
    float camera_turn_deg = 25.0f;
    float teleport_min = 20.0f;            // world units; the test uses max(4 * radius, teleport_min)
    float teleport_radius_factor = 4.0f;
    float teleport_ratio = 4.0f;           // times the previous step of the object
    float flip_deg = 120.0f;
    float scale_ratio = 2.0f;
    float dt_clamp = 0.2f;
    // Objects drawn in only one of the two frames: true = shown for the whole interval with the one
    // known world matrix (right for scenery entering or leaving the view, which does not move in
    // the world); false = A's until t = 0.5, B's from 0.5. Excluded pairs always switch at 0.5.
    bool one_sided_hold = true;
    bool require_consecutive = false;      // treat non-consecutive capture serials as a cut (set this in the live game,
                                           // together with SceneCapture::mark_gap(); the offline tools pair arbitrary snapshots)
};

struct InterpResult {
    uint32_t cut = 0;                      // CutReason bits; non-zero means "no interpolation": out is A (t < 0.5) or B
    uint32_t matched = 0, swap_matched = 0, only_a = 0, only_b = 0, excluded = 0;
    uint32_t particles_b = 0, particles_a_only = 0, particles_unborn = 0;
    float camera_step = 0, camera_turn_deg = 0;
    float max_object_step = 0;             // largest world translation among matched objects
};

class SceneInterpolator {
public:
    InterpOptions options;
    // t in [0, 1]. t <= 0 returns A, t >= 1 returns B (exact copies). out may be reused across
    // calls; it must not alias a or b.
    InterpResult interpolate(const SceneFrame& a, const SceneFrame& b, float t, SceneFrame& out);
    // Parallel to out.objects after interpolate().
    const std::vector<ObjectInterpInfo>& object_info() const { return info_; }
    // Whole-frame exclusion test only (section 3.1 of the design).
    uint32_t cut_reasons(const SceneFrame& a, const SceneFrame& b, float* step = nullptr, float* turn_deg = nullptr);

private:
    std::vector<ObjectInterpInfo> info_;
    std::vector<int32_t> table_;           // open-addressing node -> index in A
    std::vector<uint8_t> used_a_;
    uint64_t pair_a_ = 0, pair_b_ = 0;
    float pair_step_ = -1, prev_step_ = -1;
};

// Keyframe meshes (SceneObject::key_*): the shape of an object in its own capture as the weight of its current mesh
// against key_prev_lodrec (1 = the current mesh). A key held for two captures is spread over two captures, so the
// body moves on every displayed frame instead of in steps; a key held for one capture is reached at its capture.
float key_shape_weight(const SceneObject& o);
// Sets morph_lodrec / morph_w of every object of a capture shown as it is, so it matches the interpolated frames.
void apply_key_shapes(SceneFrame& f);

// Matrix interpolation used for objects and the camera: rotation by slerp of the orthonormalised
// basis, the residual stretch (scale / shear / reflection) linearly, translation linearly.
// Reproduces a at t = 0 and b at t = 1 to float rounding.
Mat34 mat_interpolate(const Mat34& a, const Mat34& b, float t);
// Angle in degrees between the rotations of two matrices.
float mat_rotation_angle_deg(const Mat34& a, const Mat34& b);

} // namespace gdl::scene
