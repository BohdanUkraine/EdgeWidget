#include "ui/YouTubeSetup.h"

#include "youtube/YouTubeMusicClient.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

void runYouTubeSetup(YouTubeMusicClient *youtubeMusic, QWidget *parent)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QObject::tr("Підключення YouTube Music"));
    dlg.setMinimumWidth(500);

    const QStringList stepTexts = {
        QObject::tr("Відкрий <a href='https://console.cloud.google.com/projectcreate'>console.cloud.google.com</a> "
                    "і створи проєкт (назва будь-яка)."),
        QObject::tr("Увімкни <a href='https://console.cloud.google.com/apis/library/youtube.googleapis.com'>"
                    "YouTube Data API v3</a>: кнопка <b>Enable</b>."),
        QObject::tr("Відкрий <a href='https://console.cloud.google.com/auth/overview'>Google Auth Platform</a> → "
                    "<b>Get started</b>: назва застосунку і твоя пошта, Audience — <b>External</b>."),
        QObject::tr("У розділі <b>Audience</b> натисни <b>Publish app</b>. Без цього (у режимі Testing) вхід "
                    "злітає кожні 7 днів, а свою пошту треба додати в <b>Test users</b>."),
        QObject::tr("<a href='https://console.cloud.google.com/auth/clients'>Clients</a> → <b>Create client</b> → "
                    "тип <b>Desktop app</b> → <b>Create</b>."),
        QObject::tr("Скопіюй <b>Client ID</b> і <b>Client secret</b> сюди (secret Google показує лише одразу після "
                    "створення)."),
    };
    auto *steps = new QLabel(QStringLiteral("<ol style='margin-left:-20px'><li>%1</li></ol>")
                                 .arg(stepTexts.join(QStringLiteral("</li><li>"))));
    steps->setOpenExternalLinks(true);
    steps->setWordWrap(true);

    auto *note = new QLabel(QObject::tr("Google попередить, що застосунок не перевірено: це твій власний клієнт, "
                                        "тож натисни <b>Advanced</b> → <b>Go to … (unsafe)</b>. Віджет просить лише "
                                        "читання: твої плейлисти й вподобане."));
    note->setWordWrap(true);

    auto *clientId = new QLineEdit(youtubeMusic->clientId());
    clientId->setPlaceholderText(QStringLiteral("…apps.googleusercontent.com"));
    auto *secret = new QLineEdit(youtubeMusic->clientSecret());
    secret->setPlaceholderText(QStringLiteral("GOCSPX-…"));
    secret->setEchoMode(QLineEdit::PasswordEchoOnEdit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(QObject::tr("Увійти з Google"));
    auto syncOk = [ok, clientId, secret] {
        ok->setEnabled(!clientId->text().trimmed().isEmpty() && !secret->text().trimmed().isEmpty());
    };
    QObject::connect(clientId, &QLineEdit::textChanged, &dlg, syncOk);
    QObject::connect(secret, &QLineEdit::textChanged, &dlg, syncOk);
    syncOk();
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *layout = new QVBoxLayout(&dlg);
    layout->addWidget(steps);
    layout->addWidget(new QLabel(QObject::tr("Client ID:")));
    layout->addWidget(clientId);
    layout->addWidget(new QLabel(QObject::tr("Client secret:")));
    layout->addWidget(secret);
    layout->addSpacing(4);
    layout->addWidget(note);
    layout->addSpacing(8);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted)
        return;
    youtubeMusic->setClient(clientId->text().trimmed(), secret->text().trimmed());
    youtubeMusic->login();
}
