#include "mail_message.h"

#include <QLocale>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace bh::core {

namespace {

bool isPlainAscii(const QString &s)
{
    for (const QChar c : s) {
        if (c.unicode() < 0x20 || c.unicode() > 0x7e)
            return false;
    }
    return true;
}

// base64 по 76 знаков в строке.
QByteArray base64Lines(const QByteArray &data)
{
    const QByteArray b64 = data.toBase64();
    QByteArray out;
    out.reserve(b64.size() + b64.size() / 76 * 2 + 2);
    for (int i = 0; i < b64.size(); i += 76) {
        out += b64.mid(i, 76);
        out += "\r\n";
    }
    return out;
}

QByteArray addressHeader(const QString &name, const QString &address)
{
    if (name.isEmpty())
        return address.toLatin1();
    return MailMessage::encodeHeader(name) + " <" + address.toLatin1() + '>';
}

QByteArray normalizeNewlines(const QString &text)
{
    QString t = text;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    t.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    return t.toUtf8();
}

} // namespace

QByteArray MailMessage::encodeHeader(const QString &value)
{
    if (isPlainAscii(value))
        return value.toLatin1();
    // Кусками не длиннее 39 байт UTF-8, не разрывая символы: строка заголовка
    // остаётся короче 78 знаков.
    QByteArray out;
    QByteArray chunk;
    const auto flush = [&] {
        if (chunk.isEmpty())
            return;
        if (!out.isEmpty())
            out += "\r\n ";
        out += "=?UTF-8?B?" + chunk.toBase64() + "?=";
        chunk.clear();
    };
    for (int i = 0; i < value.size(); ++i) {
        int len = value.at(i).isHighSurrogate() && i + 1 < value.size() ? 2 : 1;
        const QByteArray bytes = value.mid(i, len).toUtf8();
        if (chunk.size() + bytes.size() > 39)
            flush();
        chunk += bytes;
        i += len - 1;
    }
    flush();
    return out;
}

QByteArray MailMessage::toMime(const QDateTime &date) const
{
    const QByteArray boundary = "=_BiblioHelper_" + QByteArray::number(QRandomGenerator::global()->generate64(), 16);
    const QString domain = fromAddress.section(QLatin1Char('@'), 1);

    QByteArray m;
    m += "From: " + addressHeader(fromName, fromAddress) + "\r\n";
    m += "To: " + toAddress.toLatin1() + "\r\n";
    if (!replyTo.isEmpty())
        m += "Reply-To: " + replyTo.toLatin1() + "\r\n";
    m += "Subject: " + encodeHeader(subject) + "\r\n";
    // Дата по RFC 5322 — английские названия дней и месяцев.
    m += "Date: " + QLocale::c().toString(date, QStringLiteral("ddd, dd MMM yyyy HH:mm:ss ")).toLatin1();
    const int offsetMin = date.offsetFromUtc() / 60;
    m += QString::asprintf("%c%02d%02d", offsetMin < 0 ? '-' : '+', std::abs(offsetMin) / 60, std::abs(offsetMin) % 60)
             .toLatin1()
         + "\r\n";
    m += "Message-ID: <" + QByteArray::number(date.toMSecsSinceEpoch()) + '.'
         + QByteArray::number(QRandomGenerator::global()->generate(), 16) + '@'
         + (domain.isEmpty() ? QByteArray("bibliohelper") : domain.toLatin1()) + ">\r\n";
    m += "MIME-Version: 1.0\r\n";
    m += "X-Mailer: BiblioHelper\r\n";
    m += "Content-Type: multipart/mixed; boundary=\"" + boundary + "\"\r\n";
    m += "\r\n";
    m += "This is a multi-part message in MIME format.\r\n";

    m += "\r\n--" + boundary + "\r\n";
    m += "Content-Type: text/plain; charset=UTF-8\r\n";
    m += "Content-Transfer-Encoding: base64\r\n\r\n";
    m += base64Lines(normalizeNewlines(text));

    for (const MailAttachment &a : attachments) {
        const QByteArray name = encodeHeader(a.fileName).replace("\r\n ", "");
        m += "\r\n--" + boundary + "\r\n";
        m += "Content-Type: " + a.mimeType + "; name=\"" + name + "\"\r\n";
        m += "Content-Transfer-Encoding: base64\r\n";
        m += "Content-Disposition: attachment; filename=\"" + name + "\"\r\n\r\n";
        m += base64Lines(a.data);
    }
    m += "\r\n--" + boundary + "--\r\n";
    return m;
}

bool looksLikeEmail(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("^[^@\\s<>\"]+@[^@\\s<>\"]+\\.[^@\\s<>\"]+$"));
    return re.match(text.trimmed()).hasMatch();
}

} // namespace bh::core
