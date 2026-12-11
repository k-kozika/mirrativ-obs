#include "plugin.hpp"
#include "media.hpp"
#include "network/socket.hpp"
#include <QDateTime>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include <utility>

namespace mr
{
using namespace std::chrono_literals;
struct Sample {
    QByteArray data;
    bool video;
    qint64 dts;
};
static QByteArray extra(obs_encoder_t *encoder)
{
    uint8_t *bytes = nullptr;
    size_t size = 0;
    if (!obs_encoder_get_extra_data(encoder, &bytes, &size) || !size)
        throw std::logic_error("エンコーダーの初期化データを取得できません。");
    return QByteArray(reinterpret_cast<char *>(bytes), qsizetype(size));
}
void encoderSettings(const Quality &q, obs_data_t *video, obs_data_t *audio)
{
    if (video) {
        obs_data_set_int(video, "bitrate", q.video);
        obs_data_set_string(video, "rate_control", "CBR");
        obs_data_set_int(video, "keyint_sec", 2);
        obs_data_set_int(video, "bframes", 0);
        obs_data_set_int(video, "bf", 0);
        obs_data_set_string(video, "profile", "baseline");
    }
    if (audio)
        obs_data_set_int(audio, "bitrate", q.audio);
}
class Output
{
  public:
    explicit Output(obs_output_t *o) : output(o) {}
    ~Output()
    {
        stop();
        if (worker.joinable())
            worker.join();
    }
    bool start()
    {
        auto &s = state();
        std::unique_lock lock(s.mutex);
        if (s.running || !s.prepared || s.prepared->title.trimmed().isEmpty()) {
            obs_output_set_last_error(output, "Mirrativ ドックで MR_ID、画質、タイトルを設定してください。");
            return false;
        }
        auto service = obs_output_get_service(output);
        if (!service || QByteArray(obs_service_get_id(service)) != ServiceId)
            return false;
        Session session = std::move(*s.prepared);
        s.prepared.reset();
        s.running = true;
        s.status = "配信を開始しています…";
        stopping = false;
        lock.unlock();
        if (worker.joinable())
            worker.join();
        bytes = 0;
        worker = std::thread([this, session = std::move(session)]() mutable { run(session); });
        return true;
    }
    void stop()
    {
        {
            std::lock_guard lock(state().mutex);
            stopping = true;
            if (state().commentSession == commentSession)
                state().commentSession.reset();
        }
        ready.notify_all();
    }
    void push(const encoder_packet *p)
    {
        std::lock_guard lock(mutex);
        if (!accepting || stopping)
            return;
        if (!p) {
            encoderFailed = true;
            ready.notify_one();
            return;
        }
        if (p->size + queuedBytes > 16 * 1024 * 1024 || queue.size() >= 256) {
            saturated = true;
            accepting = false;
        } else {
            queue.push_back({QByteArray(reinterpret_cast<const char *>(p->data), qsizetype(p->size)),
                             p->type == OBS_ENCODER_VIDEO, p->sys_dts_usec});
            queuedBytes += p->size;
        }
        ready.notify_one();
    }
    std::atomic_uint64_t bytes{0};

  private:
    obs_output_t *output;
    std::shared_ptr<const Session> commentSession;
    std::atomic_bool stopping{false};
    std::thread worker;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Sample> queue;
    size_t queuedBytes = 0;
    bool accepting = false, saturated = false, encoderFailed = false;
    void resetQueue(bool accept)
    {
        std::lock_guard lock(mutex);
        queue.clear();
        queuedBytes = 0;
        accepting = accept;
        saturated = false;
    }
    void validate(const Quality &q)
    {
        auto video = obs_output_get_video_encoder(output);
        auto audio = obs_output_get_audio_encoder(output, 0);
        if (!video || !audio || QByteArray(obs_encoder_get_codec(video)) != "h264" ||
            QByteArray(obs_encoder_get_codec(audio)) != "aac")
            throw std::runtime_error("OBS の配信エンコーダーを H.264 と AAC に設定してください。");
        if (obs_encoder_active(video) || obs_encoder_active(audio))
            throw std::runtime_error("同じエンコーダーを使う録画を停止してから配信を開始してください。");
        auto parent = obs_encoder_parent_video(video);
        if (!parent)
            throw std::runtime_error("OBS に映像出力がありません。");
        const auto info = video_output_get_info(parent);
        const auto required = quint64(info->fps_den) * q.fps;
        if (!required || info->fps_num % required)
            throw std::runtime_error(
                QString("OBS は %1/%2 fps です。映像設定を %3 fps またはその整数倍にしてください。")
                    .arg(info->fps_num)
                    .arg(info->fps_den)
                    .arg(q.fps)
                    .toStdString());
        if (!obs_encoder_set_frame_rate_divisor(video, info->fps_num / required))
            throw std::runtime_error("配信 fps を適用できません。");
        obs_encoder_set_scaled_size(video, q.width, q.height);
        if (obs_encoder_get_width(video) != uint32_t(q.width) ||
            obs_encoder_get_height(video) != uint32_t(q.height))
            throw std::runtime_error("選択した解像度を OBS に適用できません。");
        if (!q.level.isEmpty()) {
            obs_audio_info info{};
            if (!obs_get_audio_info(&info) || info.samples_per_sec != 44100 || info.speakers != SPEAKERS_MONO)
                throw std::runtime_error(
                    "Android 画質では OBS の音声設定を 44.1 kHz・モノラルにしてください。");
        }
    }
    void configure(const Quality &q)
    {
        auto video = obs_output_get_video_encoder(output);
        auto audio = obs_output_get_audio_encoder(output, 0);
        auto vs = obs_encoder_get_settings(video);
        auto as = obs_encoder_get_settings(audio);
        encoderSettings(q, vs, as);
        obs_encoder_update(video, vs);
        obs_encoder_update(audio, as);
        obs_data_release(vs);
        obs_data_release(as);
        if (!obs_output_can_begin_data_capture(output, 0) || !obs_output_initialize_encoders(output, 0))
            throw std::runtime_error("OBS が配信エンコーダーを初期化できません。");
    }
    void stream(Api &api, const QUrl &url, const Quality &q)
    {
        bool capture = false;
        unsigned retries = 0;
        uint64_t last = 0;
        qint64 offset = 0;
        auto heartbeat = [&] {
            try {
                api.pollHeartbeat();
            } catch (const std::exception &e) {
                status(QString("配信中  ") + e.what());
            }
        };
        while (!stopping) {
            Socket socket(stopping);
            try {
                socket.connect(url);
                if (stopping)
                    break;
                resetQueue(true);
                if (!capture) {
                    if (!obs_output_begin_data_capture(output, 0))
                        throw std::logic_error("OBS からの取得を開始できません。");
                    capture = true;
                }
                status("配信中  " + q.label());
                bool needIdr = true, needAsc = true;
                AvcConfig avc;
                while (!stopping) {
                    socket.poll();
                    heartbeat();
                    std::unique_lock lock(mutex);
                    ready.wait_for(lock, 15ms,
                                   [&] { return stopping || encoderFailed || saturated || !queue.empty(); });
                    if (encoderFailed)
                        throw std::logic_error("OBS のエンコーダーが停止しました。");
                    if (saturated)
                        throw std::runtime_error("送信待ちが上限に達しました。");
                    if (queue.empty() || stopping)
                        continue;
                    auto sample = std::move(queue.front());
                    queue.pop_front();
                    queuedBytes -= sample.data.size();
                    lock.unlock();
                    if (!offset)
                        offset = QDateTime::currentMSecsSinceEpoch() * 1000000 - sample.dts * 1000;
                    auto send = [&](int track, int type, const QByteArray &payload) {
                        last = std::max(last + 1, uint64_t(offset + sample.dts * 1000));
                        auto packet = message(track, type, last, payload);
                        socket.send(packet);
                        bytes += packet.size();
                    };
                    if (sample.video) {
                        if (avc.sps.isEmpty())
                            avc = config(extra(obs_output_get_video_encoder(output)));
                        bool idr;
                        auto frame = avcFrame(sample.data, avc.lengthSize, idr);
                        if (needIdr) {
                            if (!idr)
                                continue;
                            send(1, 1, avc.sps);
                            send(1, 2, avc.pps);
                            needIdr = false;
                        }
                        send(1, idr ? 4 : 5, frame);
                        retries = 0;
                    } else {
                        if (needAsc) {
                            auto asc = extra(obs_output_get_audio_encoder(output, 0));
                            if (asc.size() < 2 || (uint8_t(asc[0]) >> 3) != 2)
                                throw std::logic_error("音声エンコーダーは AAC-LC を選んでください。");
                            send(2, 1, asc);
                            needAsc = false;
                        }
                        send(2, 2, sample.data);
                    }
                }
                socket.close();
            } catch (const std::runtime_error &) {
                resetQueue(false);
                if (stopping)
                    break;
                if (++retries > 9)
                    throw;
                status(QString("再接続中 (%1/9)").arg(retries));
                const auto until = std::chrono::steady_clock::now() +
                                   std::chrono::seconds(std::min(30u, 1u << (retries - 1)));
                while (!stopping && std::chrono::steady_clock::now() < until) {
                    heartbeat();
                    std::unique_lock lock(mutex);
                    ready.wait_for(lock, 100ms, [&] { return stopping.load(); });
                }
            }
        }
    }
    void run(Session &session)
    {
        Api api(session);
        int code = OBS_OUTPUT_SUCCESS;
        QString result = "配信を終了しました。";
        try {
            validate(session.quality);
            if (!stopping) {
                if (session.live.isEmpty()) {
                    const auto options = api.prepare();
                    const auto &q = session.quality;
                    auto match = std::find_if(options.begin(), options.end(), [&](const Quality &item) {
                        return item.level == q.level && item.name == q.name && item.width == q.width &&
                               item.height == q.height && item.fps == q.fps && item.audio == q.audio;
                    });
                    if (match == options.end())
                        throw std::runtime_error(
                            "利用できる画質が変わりました。ドックで MR_ID を再入力してください。");
                    session.quality = *match;
                }
                if (stopping)
                    throw std::runtime_error("配信開始を取り消しました。");
                auto url = api.start(stopping);
                if (!stopping) {
                    {
                        std::lock_guard lock(state().mutex);
                        state().selected = session.quality;
                    }
                    configure(session.quality);
                    {
                        std::lock_guard lock(state().mutex);
                        if (!stopping)
                            state().commentSession = commentSession = std::make_shared<Session>(session);
                    }
                    {
                        std::lock_guard lock(mutex);
                        encoderFailed = false;
                    }
                    stream(api, url, session.quality);
                }
            }
        } catch (const std::exception &e) {
            if (!stopping) {
                result = QString::fromUtf8(e.what());
                code = OBS_OUTPUT_ERROR;
            }
        }
        resetQueue(false);
        {
            std::lock_guard lock(state().mutex);
            state().commentSession.reset();
            commentSession.reset();
        }
        try {
            api.end();
        } catch (const std::exception &e) {
            result += " 終了通知失敗  " + QString::fromUtf8(e.what());
        }
        if (code != OBS_OUTPUT_SUCCESS)
            obs_output_set_last_error(output, result.toUtf8().constData());
        {
            std::lock_guard lock(state().mutex);
            state().prepared = session; // Empty live ID reserves a fresh room on the next OBS start.
            state().running = false;
            state().status = result;
        }
        obs_output_signal_stop(output, code);
    }
};
void registerOutput()
{
    obs_output_info info{};
    info.id = OutputId;
    info.flags = OBS_OUTPUT_AV | OBS_OUTPUT_ENCODED | OBS_OUTPUT_SERVICE;
    info.protocols = "MR";
    info.encoded_video_codecs = "h264";
    info.encoded_audio_codecs = "aac";
    info.get_name = [](void *) { return "Mirrativ LLStream v1"; };
    info.create = [](obs_data_t *, obs_output_t *o) -> void * { return new Output(o); };
    info.destroy = [](void *o) { delete static_cast<Output *>(o); };
    info.start = [](void *o) { return static_cast<Output *>(o)->start(); };
    info.stop = [](void *o, uint64_t) { static_cast<Output *>(o)->stop(); };
    info.encoded_packet = [](void *o, encoder_packet *p) { static_cast<Output *>(o)->push(p); };
    info.get_total_bytes = [](void *o) { return static_cast<Output *>(o)->bytes.load(); };
    obs_register_output(&info);
}
} // namespace mr
