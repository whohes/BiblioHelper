#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QVector>

namespace bh::core {

// Письмо в формате MIME (RFC 5322 / 2045): текст и вложения.
// Текст и вложения кодируются base64, поэтому в письме только ASCII-строки
// не длиннее 76 знаков — его примет любой почтовый сервер.
struct MailAttachment
{
    QString fileName;    // «journal.txt»
    QByteArray mimeType; // «text/plain; charset=UTF-8», «image/png»
    QByteArray data;
};

struct MailMessage
{
    QString fromAddress;
    QString fromName;
    QString toAddress;
    QString replyTo;     // пусто — без Reply-To
    QString subject;
    QString text;
    QVector<MailAttachment> attachments;

    // Готовое письмо со строками через CRLF (без завершающей точки SMTP).
    QByteArray toMime(const QDateTime &date = QDateTime::currentDateTime()) const;

    // «=?UTF-8?B?...?=» для заголовков с кириллицей; ASCII — как есть.
    static QByteArray encodeHeader(const QString &value);
};

// Похоже ли на адрес почты: «имя@домен.зона», без пробелов.
bool looksLikeEmail(const QString &text);

} // namespace bh::core
