#include "problem_report_dialog.h"

#include "core/app_settings.h"
#include "core/support_mail.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSslCertificate>
#include <QStyle>
#include <QVBoxLayout>

namespace bh::ui {

namespace {

// Корневые сертификаты (в том числе Google) на случай, если в Windows 7 они устарели.
QList<QSslCertificate> bundledRoots()
{
    QFile file(QStringLiteral(":/certs/roots.pem"));
    return file.open(QIODevice::ReadOnly) ? QSslCertificate::fromData(file.readAll(), QSsl::Pem)
                                          : QList<QSslCertificate>();
}

QString noInternetHint()
{
    return QStringLiteral("Если интернета на этом компьютере нет, напишите письмо на адрес <b>%1</b> "
                          "с любого компьютера или телефона, где интернет есть.")
        .arg(core::AppSettings::supportEmail());
}

} // namespace

ProblemReportDialog::ProblemReportDialog(core::ProblemReport report, QWidget *parent)
    : QDialog(parent)
    , m_report(std::move(report))
    , m_sender(new core::SmtpSender(this))
{
    setWindowTitle(QStringLiteral("Сообщить о проблеме"));
    resize(680, 600);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(8);

    auto *intro = new QLabel(QStringLiteral("Опишите, что случилось: что вы делали, что ожидали и что получилось. "
                                            "Затем нажмите «Отправить» — программа сама отправит сообщение "
                                            "разработчикам."),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_text = new QPlainTextEdit(this);
    m_text->setPlaceholderText(QStringLiteral("Например: нажимаю «Сохранить» — появляется сообщение «файл занят», "
                                              "хотя Excel закрыт."));
    layout->addWidget(m_text, 1);

    layout->addWidget(new QLabel(QStringLiteral("Как с вами связаться, если понадобится уточнить (почта или "
                                                "телефон, необязательно):"),
                                 this));
    m_contact = new QLineEdit(this);
    layout->addWidget(m_contact);

    m_details = new QCheckBox(QStringLiteral("Добавить версию программы и Windows, имя файла и журнал действий"), this);
    m_details->setChecked(true);
    layout->addWidget(m_details);
    m_screenshot = new QCheckBox(QStringLiteral("Приложить снимок окна программы"), this);
    m_screenshot->setChecked(!m_report.screenshotPng.isEmpty());
    m_screenshot->setEnabled(!m_report.screenshotPng.isEmpty());
    layout->addWidget(m_screenshot);

    auto *note = new QLabel(QStringLiteral("Для отправки нужен интернет. ") + noInternetHint(), this);
    note->setWordWrap(true);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    note->setObjectName(QStringLiteral("emptyState"));
    layout->addWidget(note);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->hide();
    layout->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(this);
    m_send = buttons->addButton(QStringLiteral("Отправить"), QDialogButtonBox::AcceptRole);
    m_send->setProperty("primary", true);
    m_send->style()->unpolish(m_send);
    m_send->style()->polish(m_send);
    m_send->setDefault(true);
    m_close = buttons->addButton(QStringLiteral("Закрыть"), QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);

    m_sender->setExtraCaCertificates(bundledRoots());
    connect(m_sender, &core::SmtpSender::finished, this, &ProblemReportDialog::onSent);
    connect(m_send, &QPushButton::clicked, this, &ProblemReportDialog::send);
    connect(buttons, &QDialogButtonBox::rejected, this, [this] {
        if (m_sender->isBusy())
            m_sender->abort();
        reject();
    });
}

core::ProblemReport ProblemReportDialog::current() const
{
    core::ProblemReport report = m_report;
    report.description = m_text->toPlainText();
    report.contact = m_contact->text();
    report.includeDetails = m_details->isChecked();
    report.includeScreenshot = m_screenshot->isChecked();
    return report;
}

void ProblemReportDialog::setSending(bool sending)
{
    m_send->setEnabled(!sending);
    m_text->setReadOnly(sending);
    m_contact->setReadOnly(sending);
    m_details->setEnabled(!sending);
    m_screenshot->setEnabled(!sending && !m_report.screenshotPng.isEmpty());
    m_status->setVisible(sending);
    if (sending)
        m_status->setText(QStringLiteral("Отправляем сообщение…"));
    if (sending)
        QApplication::setOverrideCursor(Qt::BusyCursor);
    else
        QApplication::restoreOverrideCursor();
}

void ProblemReportDialog::send()
{
    if (m_sender->isBusy())
        return;
    if (m_text->toPlainText().trimmed().isEmpty()) {
        QMessageBox::information(this, windowTitle(),
                                 QStringLiteral("Напишите, пожалуйста, что случилось — хотя бы пару слов."));
        m_text->setFocus();
        return;
    }
    const core::SmtpAccount account = core::SupportMail::account();
    const core::ProblemReport report = current();
    setSending(true);
    m_sender->send(account, report.toMail(account.user, core::AppSettings::supportEmail()));
}

void ProblemReportDialog::onSent(core::SmtpSender::Error error)
{
    using E = core::SmtpSender::Error;
    setSending(false);
    emit sendFinished(error == E::None, m_sender->lastDetails());
    if (error == E::None) {
        QMessageBox::information(this, windowTitle(),
                                 QStringLiteral("Спасибо! Сообщение отправлено. Мы постараемся разобраться "
                                                "как можно скорее."));
        accept();
        return;
    }

    QString reason;
    switch (error) {
    case E::NoConnection:
    case E::Timeout:
        reason = QStringLiteral("Не получилось связаться с почтовым сервером. Скорее всего, на компьютере "
                                "нет интернета. Проверьте подключение и нажмите «Отправить» ещё раз.");
        break;
    case E::Tls:
        reason = QStringLiteral("Не получилось установить защищённое соединение. Проверьте, что на компьютере "
                                "правильные дата и время, и нажмите «Отправить» ещё раз.");
        break;
    case E::NotConfigured:
        reason = QStringLiteral("В этой версии программы отправка сообщений не настроена.");
        break;
    case E::Auth:
    case E::Rejected:
    case E::None:
        reason = QStringLiteral("Почтовый сервер не принял сообщение. Попробуйте позже.");
        break;
    }
    QMessageBox box(QMessageBox::Warning, windowTitle(),
                    QStringLiteral("Сообщение не отправлено."), QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.setInformativeText(reason + QStringLiteral("<br><br>") + noInternetHint());
    box.exec();
}

} // namespace bh::ui
