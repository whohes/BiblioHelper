#include "problem_report.h"

#include <algorithm>

namespace bh::core {

QString ProblemReport::subject() const
{
    return QStringLiteral("BiblioHelper %1: сообщение о проблеме").arg(appVersion);
}

namespace {

QString logLine(const LogEntry &e)
{
    QString line = QStringLiteral("%1  %2").arg(e.time.toString(QStringLiteral("dd.MM.yyyy HH:mm")), e.actionTitle());
    if (e.count >= 0)
        line += QStringLiteral(" (%1 экз.)").arg(e.count);
    if (!e.details.isEmpty())
        line += QStringLiteral(": ") + (e.details.size() > 160 ? e.details.left(157) + QStringLiteral("…") : e.details);
    return line;
}

QString buildBody(const ProblemReport &r, int logLines)
{
    QString text = r.description.trimmed();
    if (text.isEmpty())
        text = QStringLiteral("(опишите, что случилось)");
    if (!r.includeDetails)
        return text;
    text += QStringLiteral("\n\n— Сведения для разбора —\n");
    text += QStringLiteral("Программа: BiblioHelper %1\n").arg(r.appVersion);
    if (!r.system.isEmpty())
        text += QStringLiteral("Система: %1\n").arg(r.system);
    if (!r.fund.isEmpty())
        text += QStringLiteral("Фонд: %1\n").arg(r.fund);
    const int n = std::min(logLines, int(r.log.size()));
    if (n > 0) {
        text += QStringLiteral("\nПоследние действия:\n");
        for (int i = 0; i < n; ++i)
            text += logLine(r.log.at(i)) + QLatin1Char('\n');
    }
    return text;
}

} // namespace

QString ProblemReport::body() const
{
    return buildBody(*this, 20);
}

QString ProblemReport::logText(int maxEntries) const
{
    QString text;
    const int n = std::min(maxEntries, int(log.size()));
    for (int i = 0; i < n; ++i)
        text += logLine(log.at(i)) + QLatin1Char('\n');
    return text;
}

MailMessage ProblemReport::toMail(const QString &from, const QString &to) const
{
    MailMessage mail;
    mail.fromAddress = from;
    mail.fromName = QStringLiteral("BiblioHelper");
    mail.toAddress = to;
    mail.subject = subject();
    const QString who = contact.trimmed();
    if (looksLikeEmail(who))
        mail.replyTo = who;
    mail.text = body();
    if (!who.isEmpty())
        mail.text = QStringLiteral("Связаться: %1\n\n").arg(who) + mail.text;
    if (includeDetails && !log.isEmpty())
        mail.attachments.push_back({QStringLiteral("journal.txt"), QByteArrayLiteral("text/plain; charset=UTF-8"),
                                    QByteArray("\xEF\xBB\xBF") + logText().toUtf8()});
    if (includeScreenshot && !screenshotPng.isEmpty())
        mail.attachments.push_back({QStringLiteral("screenshot.png"), QByteArrayLiteral("image/png"), screenshotPng});
    return mail;
}

} // namespace bh::core
