#pragma once

#include "action_log.h"
#include "mail_message.h"

#include <QString>
#include <QByteArray>
#include <QVector>

namespace bh::core {

// Письмо «Сообщить о проблеме»: описание от пользователя и сведения
// для разбора (версия программы и Windows, открытый фонд, последние записи журнала).
struct ProblemReport
{
    QString description;
    QString appVersion;
    QString system;      // «Windows 7 Service Pack 1 (6.1)»
    QString fund;        // имя открытого файла фонда
    QString contact;     // как связаться с человеком (почта или телефон), необязательно
    QVector<LogEntry> log;  // новые первыми
    QByteArray screenshotPng;  // снимок окна программы, пусто — без него
    bool includeDetails = true;
    bool includeScreenshot = true;

    QString subject() const;
    QString body() const;
    // Журнал целиком (до 200 записей) — вложение journal.txt.
    QString logText(int maxEntries = 200) const;
    // Готовое письмо: текст, журнал и снимок окна вложениями (если отмечены).
    // Если contact похож на адрес почты, ответ «Ответить» пойдёт на него.
    MailMessage toMail(const QString &from, const QString &to) const;
};

} // namespace bh::core
