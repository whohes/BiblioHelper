#pragma once

#include "core/problem_report.h"
#include "core/smtp_sender.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace bh::ui {

// «Сообщить о проблеме»: человек описывает проблему и жмёт «Отправить» —
// программа сама отправляет письмо на адрес поддержки через служебный ящик
// (SMTP, core::SupportMail). Почтовая программа и своя почта не нужны.
// Без интернета отправить нельзя: форма об этом предупреждает и даёт адрес.
class ProblemReportDialog : public QDialog
{
    Q_OBJECT

public:
    ProblemReportDialog(core::ProblemReport report, QWidget *parent = nullptr);

signals:
    // Для журнала: письмо ушло (ok) или нет и почему.
    void sendFinished(bool ok, const QString &details);

private:
    core::ProblemReport current() const;
    void send();
    void onSent(core::SmtpSender::Error error);
    void setSending(bool sending);

    core::ProblemReport m_report;
    core::SmtpSender *m_sender = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QLineEdit *m_contact = nullptr;
    QCheckBox *m_details = nullptr;
    QCheckBox *m_screenshot = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_send = nullptr;
    QPushButton *m_close = nullptr;
};

} // namespace bh::ui
