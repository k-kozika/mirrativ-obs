#include "credentials.hpp"
#include "settings.hpp"
#include <QHBoxLayout>
#include <QVBoxLayout>

namespace mr
{
static constexpr char MrId[] = "mr_id";

bool validMrId(const QString &token)
{
    if (token.isEmpty())
        return false;
    for (auto ch : token)
        if (ch.unicode() <= 32 || ch.unicode() >= 127 || ch == ';' || ch == ',')
            return false;
    return true;
}
Credentials::Credentials(QLineEdit &edit, QWidget *parent) : QWidget(parent), input(edit)
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto buttons = new QHBoxLayout;
    save.setObjectName("mirrativ-account-save");
    save.setAccessibleName("MR_ID を保存");
    save.setToolTip("MR_ID を OBS のプラグイン設定に保存");
    forget.setObjectName("mirrativ-account-forget");
    forget.setAccessibleName("保存済みの MR_ID を削除");
    buttons->addWidget(&save);
    buttons->addWidget(&forget);
    layout->addLayout(buttons);
    layout->addWidget(&feedback);
    feedback.setTextFormat(Qt::PlainText);
    feedback.setWordWrap(true);
    feedback.hide();
    auto settings = loadSettings();
    if (settings) {
        const auto token = QString::fromUtf8(obs_data_get_string(settings, MrId));
        if (validMrId(token))
            input.setText(token);
        forget.setEnabled(obs_data_has_user_value(settings, MrId));
    } else {
        forget.setEnabled(false);
    }
    save.setEnabled(validMrId(input.text().trimmed()));
    connect(&input, &QLineEdit::textChanged, this, [this](const QString &text) {
        feedback.hide();
        save.setEnabled(validMrId(text.trimmed()));
    });
    connect(&save, &QPushButton::clicked, this, [this] {
        const auto token = input.text().trimmed();
        if (validMrId(token))
            store(token);
    });
    connect(&forget, &QPushButton::clicked, this, [this] { store({}); });
}
void Credentials::store(const QString &token)
{
    auto settings = loadSettings();
    if (token.isEmpty())
        obs_data_erase(settings, MrId);
    else
        obs_data_set_string(settings, MrId, token.toUtf8().constData());
    if (saveSettings(settings)) {
        forget.setEnabled(!token.isEmpty());
        feedback.setText(token.isEmpty() ? "保存済みの MR_ID を削除しました。" : "MR_ID を保存しました。");
    } else {
        feedback.setText("MR_ID の設定を書き込めませんでした。");
    }
    feedback.show();
}
} // namespace mr
