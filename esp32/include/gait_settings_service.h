#pragma once

#include <settings/gait_settings.h>
#include <template/stateful_persistence.h>
#include <template/stateful_proto_handler.h>
#include <template/stateful_service.h>
#include <atomic>

/**
 * Owns the gait settings (settings/gait_settings.h) and their file. The file holds them as stored, a field of 0 the
 * variant's default; a client reads and writes them against the active variant, which the control task sets.
 */
class GaitSettingsService : public StatefulService<GaitSettings> {
  public:
    explicit GaitSettingsService(const char *file = GAIT_SETTINGS_FILE)
        : protoHandler([this](const GaitSettings &settings,
                              GaitSettings &proto) { GaitSettings_read(settings, proto, _config.load()); },
                       [this](const GaitSettings &proto, GaitSettings &settings) {
                           return GaitSettings_update(proto, settings, _config.load());
                       },
                       this, api_GaitSettings_fields),
          _persistence(GaitSettings_stored, GaitSettings_load, this, file, api_GaitSettings_fields,
                       api_GaitSettings_size, GaitSettings_defaults()) {}

    void begin() { _persistence.readFromFS(); }

    /** The active variant's geometry, whose defaults a client reads and writes against; null while none is chosen. */
    void useConfig(const KinConfig *config) { _config.store(config); }

    /** Each gait's tuning as stored, the trot's first, a field of 0 the variant's default: for the walk. */
    std::array<GaitTuning, 2> tunings() const {
        std::array<GaitTuning, 2> tunings {};
        read([&tunings](const GaitSettings &settings) { tunings = gaitTunings(settings); });
        return tunings;
    }

    StatefulProtoHandler<GaitSettings, GaitSettings> protoHandler;

  private:
    std::atomic<const KinConfig *> _config {nullptr};
    FSPersistencePB<GaitSettings> _persistence;
};
