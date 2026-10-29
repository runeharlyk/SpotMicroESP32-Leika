#pragma once

// The gait settings: each walking gait's stride, stand ratio and cadence (walk_state.h's GaitTuning), stored per robot.
// A field holds 0 for the variant's default, so a robot whose variant changes walks the new one's defaults where it was
// never tuned; read for a client, every field is reported as the gait walks it on the active variant, and a write of
// that default, or of 0, stores 0 again.

#include <platform_shared/api.pb.h>
#include <motion_states/walk_state.h>
#include <template/state_result.h>
#include <utils/finite.h>
#include <array>

using GaitSettings = api_GaitSettings;
using GaitParameters = api_GaitParameters;

// A field is 0 or in its range. Finite first: under -Ofast a NaN compares equal to 0.
struct GaitRange {
    float min, max;
    bool admits(float value) const { return isFinite(value) && (value == 0 || (value >= min && value <= max)); }
};

// What a gait walks at all: a stride short enough to step is still a step; the trot's duty keeps its diagonal pairs
// from swinging together, and the crawl's leaves every foot down between two swings, where the body shifts over the
// next three; a cadence the joints' speed cap does not slow to a crawl anyway.
inline constexpr GaitRange STRIDE_RANGE {0.2f, 1}, TROT_STAND_RATIO_RANGE {0.5f, 0.9f},
    CRAWL_STAND_RATIO_RANGE {0.8f, 0.95f}, CADENCE_RANGE {0.25f, 6};

inline GaitSettings GaitSettings_defaults() {
    GaitSettings settings = api_GaitSettings_init_zero;
    settings.has_trot = settings.has_crawl = true;
    return settings;
}

/** Why a write of `settings` is refused, or nullptr: a field neither 0 nor in its gait's range. */
inline const char *GaitSettings_refusal(const GaitSettings &settings) {
    const auto refusal = [](bool present, const GaitParameters &gait, const GaitRange &standRatio, const char *stride,
                            const char *stand, const char *cadence) -> const char * {
        if (!present) return nullptr;
        if (!STRIDE_RANGE.admits(gait.stride)) return stride;
        if (!standRatio.admits(gait.stand_ratio)) return stand;
        if (!CADENCE_RANGE.admits(gait.cadence)) return cadence;
        return nullptr;
    };
    if (const char *trot =
            refusal(settings.has_trot, settings.trot, TROT_STAND_RATIO_RANGE, "Trot stride must be 0.2 to 1",
                    "Trot stand ratio must be 0.5 to 0.9", "Trot cadence must be 0.25 to 6 cycles/s"))
        return trot;
    return refusal(settings.has_crawl, settings.crawl, CRAWL_STAND_RATIO_RANGE, "Crawl stride must be 0.2 to 1",
                   "Crawl stand ratio must be 0.8 to 0.95", "Crawl cadence must be 0.25 to 6 cycles/s");
}

inline GaitTuning gaitTuningOf(const GaitParameters &parameters) {
    return {parameters.stride, parameters.stand_ratio, parameters.cadence};
}

/** Each gait's tuning as stored, the trot's first, a field of 0 the variant's default (WalkState::useGaitTuning). */
inline std::array<GaitTuning, 2> gaitTunings(const GaitSettings &settings) {
    return {gaitTuningOf(settings.trot), gaitTuningOf(settings.crawl)};
}

/** As stored: what the file holds, and what a file read at boot is checked as. */
inline void GaitSettings_stored(const GaitSettings &settings, GaitSettings &proto) { proto = settings; }
inline StateUpdateResult GaitSettings_load(const GaitSettings &proto, GaitSettings &settings) {
    if (GaitSettings_refusal(proto)) return StateUpdateResult::ERROR;
    settings = proto;
    settings.has_trot = settings.has_crawl = true;
    return StateUpdateResult::CHANGED;
}

namespace gait_settings_detail {

inline void fillDefaults(GaitParameters &parameters, const GaitTuning &fallback) {
    if (parameters.stride == 0) parameters.stride = fallback.stride;
    if (parameters.stand_ratio == 0) parameters.stand_ratio = fallback.stand_ratio;
    if (parameters.cadence == 0) parameters.cadence = fallback.cadence;
}

inline void storeWithoutDefaults(const GaitParameters &written, GaitParameters &stored, const GaitTuning &fallback) {
    stored.stride = written.stride == fallback.stride ? 0 : written.stride;
    stored.stand_ratio = written.stand_ratio == fallback.stand_ratio ? 0 : written.stand_ratio;
    stored.cadence = written.cadence == fallback.cadence ? 0 : written.cadence;
}

} // namespace gait_settings_detail

/**
 * For a client: every field as the gait walks it on the variant `config` describes, the stored value or the variant's
 * default; with no variant chosen, as stored.
 */
inline void GaitSettings_read(const GaitSettings &settings, GaitSettings &proto, const KinConfig *config) {
    proto = settings;
    proto.has_trot = proto.has_crawl = true;
    if (!config) return;
    gait_settings_detail::fillDefaults(proto.trot, WalkState::defaultTuning(WALK_GAIT::TROT, *config));
    gait_settings_detail::fillDefaults(proto.crawl, WalkState::defaultTuning(WALK_GAIT::CRAWL, *config));
}

/** A client's write: refused whole if any field is out of its range; a gait it leaves out keeps what is stored. */
inline StateUpdateResult GaitSettings_update(const GaitSettings &proto, GaitSettings &settings,
                                             const KinConfig *config) {
    if (GaitSettings_refusal(proto)) return StateUpdateResult::ERROR;
    const auto store = [config](const GaitParameters &written, GaitParameters &stored, WALK_GAIT gait) {
        if (config)
            gait_settings_detail::storeWithoutDefaults(written, stored, WalkState::defaultTuning(gait, *config));
        else
            stored = written;
    };
    if (proto.has_trot) store(proto.trot, settings.trot, WALK_GAIT::TROT);
    if (proto.has_crawl) store(proto.crawl, settings.crawl, WALK_GAIT::CRAWL);
    settings.has_trot = settings.has_crawl = true;
    return StateUpdateResult::CHANGED;
}
