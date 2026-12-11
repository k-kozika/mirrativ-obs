#include "plugin.hpp"
#include "comments/comments.hpp"
#include "config/credentials.hpp"
#include "config/settings.hpp"
#include <obs-frontend-api.h>
#include <QComboBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrentRun>
#include <utility>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void) { return "Mirrativ LLStream v1 streaming output"; }

namespace mr
{
State &state()
{
    static State instance;
    return instance;
}
void status(QString text)
{
    std::lock_guard lock(state().mutex);
    state().status = std::move(text);
}
static Quality selected()
{
    std::lock_guard lock(state().mutex);
    return state().selected;
}
static void registerService()
{
    obs_service_info info{};
    info.id = ServiceId;
    info.get_name = [](void *) { return "Mirrativ"; };
    info.create = [](obs_data_t *, obs_service_t *) -> void * { return new obs_service_resolution{}; };
    info.destroy = [](void *data) { delete static_cast<obs_service_resolution *>(data); };
    info.get_protocol = [](void *) { return "MR"; };
    info.get_output_type = [](void *) { return OutputId; };
    info.get_supported_video_codecs = [](void *) {
        static const char *c[] = {"h264", nullptr};
        return c;
    };
    info.get_supported_audio_codecs = [](void *) {
        static const char *c[] = {"aac", nullptr};
        return c;
    };
    info.get_supported_resolutions = [](void *data, obs_service_resolution **res, size_t *count) {
        auto q = selected();
        auto r = static_cast<obs_service_resolution *>(data);
        *r = {q.width, q.height};
        *count = q.width ? 1 : 0;
        *res = q.width ? r : nullptr;
    };
    info.get_max_fps = [](void *, int *fps) { *fps = selected().fps; };
    info.get_max_bitrate = [](void *, int *v, int *a) {
        auto q = selected();
        *v = q.video;
        *a = q.audio;
    };
    info.apply_encoder_settings = [](void *, obs_data_t *v, obs_data_t *a) {
        auto q = selected();
        if (q.width)
            encoderSettings(q, v, a);
    };
    info.can_try_to_connect = [](void *) {
        std::lock_guard lock(state().mutex);
        return state().prepared && !state().prepared->title.isEmpty();
    };
    info.initialize = [](void *, obs_output_t *o) { return !strcmp(obs_output_get_id(o), OutputId); };
    obs_register_service(&info);
}

struct Preparation {
    Session session;
    QList<Quality> options;
    QString error;
};
static void release(Session session)
{
    try {
        Api(session).end();
    } catch (const std::exception &e) {
        blog(LOG_WARNING, "[Mirrativ] %s", e.what());
    }
}
class Dock : public QWidget
{
    QLineEdit id, title;
    QComboBox choices;
    QPushButton action;
    QLabel feedback;
    QThreadPool pool;
    QTimer timer;
    QFutureWatcher<Preparation> watcher;
    QList<Quality> options;
    bool loading = false, closing = false, startAfterLoad = false;
    quint64 generation = 0, requested = 0;
    void discard()
    {
        std::optional<Session> old;
        {
            std::lock_guard lock(state().mutex);
            old = std::exchange(state().prepared, {});
            if (!state().running)
                state().selected = {};
        }
        if (old)
            pool.start([s = std::move(*old)]() mutable { release(std::move(s)); });
    }
    void clear()
    {
        ++generation;
        startAfterLoad = false;
        discard();
        options.clear();
        choices.clear();
        status({});
    }
    void load()
    {
        if (loading || closing || id.text().trimmed().isEmpty())
            return;
        {
            std::lock_guard lock(state().mutex);
            if (state().prepared || state().running)
                return;
        }
        const auto value = id.text().trimmed();
        if (!validMrId(value)) {
            status("MR_ID には Cookie の値だけを入力してください。");
            return;
        }
        auto token = value.toLatin1();
        requested = generation;
        loading = true;
        status("配信枠と画質を取得しています…");
        watcher.setFuture(QtConcurrent::run(&pool, [token] {
            Preparation p;
            p.session.id = token;
            try {
                p.options = Api(p.session).prepare();
                if (p.options.isEmpty())
                    p.error = "利用可能な H.264 / AAC 画質がありません。";
            } catch (const std::exception &e) {
                p.error = QString::fromUtf8(e.what());
            }
            return p;
        }));
    }
    void loaded()
    {
        loading = false;
        auto p = watcher.result();
        watcher.setFuture({});
        if (requested != generation || closing || !p.error.isEmpty()) {
            if (!p.session.live.isEmpty())
                pool.start([s = std::move(p.session)]() mutable { release(std::move(s)); });
            if (requested != generation && !closing)
                load();
            else if (!closing) {
                status(p.error);
                startAfterLoad = false;
            }
            return;
        }
        QString previous = choices.currentText();
        options = p.options;
        choices.clear();
        for (const auto &q : options)
            choices.addItem(q.label());
        int index = choices.findText(previous);
        choices.setCurrentIndex(std::max(0, index));
        p.session.quality = options[choices.currentIndex()];
        p.session.title = title.text().trimmed();
        {
            std::lock_guard lock(state().mutex);
            state().selected = p.session.quality;
            state().prepared = std::move(p.session);
            state().status = "配信準備完了";
        }
        if (std::exchange(startAfterLoad, false))
            start();
    }
    void start()
    {
        if (closing || obs_frontend_streaming_active() || title.text().trimmed().isEmpty())
            return;
        bool prepared;
        {
            std::lock_guard lock(state().mutex);
            if (state().running)
                return;
            prepared = state().prepared.has_value();
        }
        if (!prepared) {
            startAfterLoad = true;
            load();
            return;
        }
        auto s = obs_service_create(ServiceId, "Mirrativ", nullptr, nullptr);
        if (!s) {
            status("Mirrativ Service を作成できません。");
            return;
        }
        obs_frontend_set_streaming_service(s);
        obs_service_release(s);
        obs_frontend_streaming_start();
    }
    void refresh()
    {
        bool running;
        {
            std::lock_guard lock(state().mutex);
            running = state().running;
            feedback.setText(state().status);
        }
        bool other = !running && obs_frontend_streaming_active();
        id.setEnabled(!running && !other);
        title.setEnabled(!running && !other);
        choices.setEnabled(!running && !other && !loading && !options.isEmpty());
        action.setText(running ? "配信停止" : "配信開始");
        action.setEnabled(!other && (running || (!loading && !id.text().trimmed().isEmpty() &&
                                                 !title.text().trimmed().isEmpty())));
    }

  public:
    Dock()
    {
        pool.setMaxThreadCount(1); // Finish releasing an obsolete draft before preparing its replacement.
        auto layout = new QFormLayout(this);
        id.setObjectName("mirrativ-account");
        title.setObjectName("mirrativ-title");
        action.setObjectName("mirrativ-stream-action");
        id.setEchoMode(QLineEdit::Password);
        layout->addRow("MR_ID", &id);
        layout->addRow(new Credentials(id, this));
        layout->addRow("タイトル", &title);
        layout->addRow("画質", &choices);
        layout->addRow(&action);
        feedback.setWordWrap(true);
        feedback.setTextFormat(Qt::PlainText);
        layout->addRow(&feedback);
        connect(&id, &QLineEdit::textEdited, this, [this] { clear(); });
        connect(&id, &QLineEdit::editingFinished, this, [this] { load(); });
        connect(&title, &QLineEdit::textChanged, this, [this] {
            std::lock_guard lock(state().mutex);
            if (state().prepared)
                state().prepared->title = title.text().trimmed();
        });
        connect(&choices, &QComboBox::currentIndexChanged, this, [this](int index) {
            std::lock_guard lock(state().mutex);
            if (state().prepared && index >= 0 && index < options.size())
                state().selected = state().prepared->quality = options[index];
        });
        connect(&action, &QPushButton::clicked, this, [this] {
            bool running;
            {
                std::lock_guard lock(state().mutex);
                running = state().running;
            }
            if (running && !obs_frontend_streaming_active()) {
                auto output = obs_frontend_get_streaming_output();
                if (output && !strcmp(obs_output_get_id(output), OutputId))
                    obs_output_force_stop(output);
                obs_output_release(output);
            } else if (running)
                obs_frontend_streaming_stop();
            else
                start();
        });
        connect(&watcher, &QFutureWatcher<Preparation>::finished, this, [this] {
            if (loading)
                loaded();
        });
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        timer.start(150);
        refresh();
    }
    void shutdown()
    {
        if (closing)
            return;
        closing = true;
        timer.stop();
        if (loading) {
            watcher.waitForFinished();
            loaded();
        }
        discard();
        pool.waitForDone();
    }
    ~Dock() override { shutdown(); }
};
class CommentDock : public QWidget
{
    QLabel waiting{"配信を開始すると、ここにコメントが表示されます。"};
    QVBoxLayout layout{this};
    std::unique_ptr<Comments> comments;
    QTimer timer;
    void refresh()
    {
        std::shared_ptr<const Session> active;
        {
            std::lock_guard lock(state().mutex);
            active = state().commentSession;
        }
        if (comments && comments->room != active)
            comments.reset();
        waiting.setVisible(!active);
        if (active && !comments) {
            comments = std::make_unique<Comments>(std::move(active));
            layout.addWidget(comments.get());
        }
    }

  public:
    CommentDock()
    {
        waiting.setWordWrap(true);
        waiting.setAlignment(Qt::AlignCenter);
        layout.addWidget(&waiting);
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        timer.start(150);
    }
    void shutdown()
    {
        timer.stop();
        comments.reset();
    }
};
static QPointer<Dock> dock;
static QPointer<CommentDock> commentDock;
static void presentMainDockOnce()
{
    static constexpr char Presented[] = "main_dock_presented";
    auto frame = qobject_cast<QDockWidget *>(dock->parentWidget());
    if (!frame)
        return;
    auto settings = loadSettings();
    if (obs_data_get_bool(settings, Presented))
        return;
    if (frame->isHidden() && frame->isFloating())
        frame->setFloating(false);
    frame->show();
    frame->raise();
    obs_data_set_bool(settings, Presented, true);
    if (!saveSettings(settings))
        blog(LOG_WARNING, "[Mirrativ] Failed to save the main dock's first-run setting");
}
static void onFrontend(obs_frontend_event event, void *)
{
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING && dock)
        presentMainDockOnce();
    if (event == OBS_FRONTEND_EVENT_EXIT) {
        if (commentDock)
            commentDock->shutdown();
        if (dock)
            dock->shutdown();
    }
}
} // namespace mr
bool obs_module_load()
{
    mr::registerService();
    mr::registerOutput();
    return true;
}
void obs_module_post_load()
{
    if (!obs_frontend_get_main_window())
        return;
    mr::dock = new mr::Dock;
    if (!obs_frontend_add_dock_by_id("mirrativ-llstream", "Mirrativ", mr::dock)) {
        delete mr::dock;
        return;
    }
    mr::commentDock = new mr::CommentDock;
    if (!obs_frontend_add_dock_by_id("mirrativ-comments", "Mirrativ コメント", mr::commentDock))
        delete mr::commentDock;
    obs_frontend_add_event_callback(mr::onFrontend, nullptr);
}
void obs_module_unload()
{
    if (mr::commentDock) {
        mr::commentDock->shutdown();
        obs_frontend_remove_dock("mirrativ-comments");
    }
    if (mr::dock) {
        obs_frontend_remove_event_callback(mr::onFrontend, nullptr);
        mr::dock->shutdown();
        obs_frontend_remove_dock("mirrativ-llstream");
    }
}
