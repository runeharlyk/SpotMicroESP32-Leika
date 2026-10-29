#pragma once

#include <pb_encode.h>
#include <pb_decode.h>
#include <platform_shared/message.pb.h>
#include <utils/psram.h>
#include <functional>
#include <map>

#define PROTO_BUFFER_SIZE 4096

template <typename T>
struct MessageTraits;

#define DEFINE_MESSAGE_TRAITS(DataType, field)                                                   \
    template <>                                                                                  \
    struct MessageTraits<socket_message_##DataType> {                                            \
        static constexpr pb_size_t tag = socket_message_Message_##field##_tag;                   \
        static void assign(socket_message_Message& msg, const socket_message_##DataType& data) { \
            msg.message.field = data;                                                            \
        }                                                                                        \
        static const socket_message_##DataType& access(const socket_message_Message& msg) {      \
            return msg.message.field;                                                            \
        }                                                                                        \
    };

DEFINE_MESSAGE_TRAITS(IMUData, imu)
DEFINE_MESSAGE_TRAITS(ModeData, mode)
DEFINE_MESSAGE_TRAITS(AnalyticsData, analytics)
DEFINE_MESSAGE_TRAITS(RSSIData, rssi)
DEFINE_MESSAGE_TRAITS(SonarData, sonar)
DEFINE_MESSAGE_TRAITS(PowerData, power)
DEFINE_MESSAGE_TRAITS(ControllerData, controller_data)
DEFINE_MESSAGE_TRAITS(WalkGaitData, walk_gait)
DEFINE_MESSAGE_TRAITS(ServoPWMData, servo_pwm)
DEFINE_MESSAGE_TRAITS(ServoStateData, servo_state)
DEFINE_MESSAGE_TRAITS(CorrelationRequest, correlation_request)
DEFINE_MESSAGE_TRAITS(CorrelationResponse, correlation_response)
DEFINE_MESSAGE_TRAITS(TelemetryHeader, telemetry_header)
DEFINE_MESSAGE_TRAITS(TelemetryBatch, telemetry_batch)
DEFINE_MESSAGE_TRAITS(TelemetryNetwork, telemetry_network)
DEFINE_MESSAGE_TRAITS(AnimationStatus, animation_status)
DEFINE_MESSAGE_TRAITS(GoalStatus, goal_status)
DEFINE_MESSAGE_TRAITS(OtaStatus, ota_status)

// Streaming file transfer messages
DEFINE_MESSAGE_TRAITS(FSDownloadMetadata, fs_download_metadata)
DEFINE_MESSAGE_TRAITS(FSDownloadData, fs_download_data)
DEFINE_MESSAGE_TRAITS(FSDownloadComplete, fs_download_complete)
DEFINE_MESSAGE_TRAITS(FSUploadData, fs_upload_data)
DEFINE_MESSAGE_TRAITS(FSUploadComplete, fs_upload_complete)

#undef DEFINE_MESSAGE_TRAITS

#define DEFINE_API_MESSAGE_TRAITS(DataType, field)                                                              template <>                                                                                                 struct MessageTraits<api_##DataType> {                                                                          static constexpr pb_size_t tag = socket_message_Message_##field##_tag;                                      static void assign(socket_message_Message& msg, const api_##DataType& data) { msg.message.field = data; }         static const api_##DataType& access(const socket_message_Message& msg) { return msg.message.field; }        };

DEFINE_API_MESSAGE_TRAITS(WifiStatus, wifi_status)
DEFINE_API_MESSAGE_TRAITS(ServoSettings, stored_servo_settings)
DEFINE_API_MESSAGE_TRAITS(PeripheralSettings, stored_peripheral_settings)
DEFINE_API_MESSAGE_TRAITS(WifiSettings, stored_wifi_settings)
DEFINE_API_MESSAGE_TRAITS(APSettings, stored_ap_settings)
DEFINE_API_MESSAGE_TRAITS(GaitSettings, stored_gait_settings)

#undef DEFINE_API_MESSAGE_TRAITS

class ProtoDecoder {
  public:
    using SubscribeHandler = std::function<void(int32_t tag, int clientId)>;
    using UnsubscribeHandler = std::function<void(int32_t tag, int clientId)>;
    using PingHandler = std::function<void(int clientId)>;
    using Filter = std::function<bool(const socket_message_Message& message, int clientId)>;

    void onSubscribe(SubscribeHandler handler) { subscribeHandler_ = handler; }
    void onUnsubscribe(UnsubscribeHandler handler) { unsubscribeHandler_ = handler; }
    void onPing(PingHandler handler) { pingHandler_ = handler; }

    /** Lets through only the messages `filter` accepts; the rest are dropped as handled. */
    void filter(Filter filter) { filter_ = std::move(filter); }

    template <typename T>
    void on(std::function<void(const T&, int)> handler) {
        handlers_[MessageTraits<T>::tag] = [handler, this](int clientId) {
            handler(MessageTraits<T>::access(*msg_), clientId);
        };
    }

    /** Decodes one message and hands it to its handler; whatever decoding allocated is freed once the handler returns. */
    bool decode(const uint8_t* data, size_t len, int clientId) {
        pb_istream_t stream = pb_istream_from_buffer(data, len);

        if (!pb_decode(&stream, socket_message_Message_fields, &*msg_)) {
            return false;
        }

        const bool handled = (filter_ && !filter_(*msg_, clientId)) || dispatch(clientId);
        pb_release(socket_message_Message_fields, &*msg_);
        return handled;
    }

  private:
    bool dispatch(int clientId) {
        switch (msg_->which_message) {
            case socket_message_Message_sub_notif_tag:
                if (subscribeHandler_) subscribeHandler_(msg_->message.sub_notif.tag, clientId);
                return true;

            case socket_message_Message_unsub_notif_tag:
                if (unsubscribeHandler_) unsubscribeHandler_(msg_->message.unsub_notif.tag, clientId);
                return true;

            case socket_message_Message_pingmsg_tag:
                if (pingHandler_) pingHandler_(clientId);
                return true;

            default: {
                auto it = handlers_.find(msg_->which_message);
                if (it != handlers_.end()) {
                    it->second(clientId);
                    return true;
                }
                return false;
            }
        }
    }

    InPsram<socket_message_Message> msg_;  // in PSRAM where the board has it, as the link's own (comm_base.hpp)
    SubscribeHandler subscribeHandler_;
    UnsubscribeHandler unsubscribeHandler_;
    PingHandler pingHandler_;
    Filter filter_;
    std::map<pb_size_t, std::function<void(int)>> handlers_;
};
