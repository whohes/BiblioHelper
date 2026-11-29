// «Сообщить о проблеме»: письмо MIME и отправка по SMTP (на поддельном сервере).

#include "core/mail_message.h"
#include "core/smtp_sender.h"
#include "core/support_mail.h"

#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

using bh::core::MailMessage;
using bh::core::SmtpAccount;
using bh::core::SmtpSender;

namespace {

// Простейший SMTP-сервер: отвечает по сценарию и запоминает, что получил.
class FakeSmtpServer : public QObject
{
public:
    QTcpServer server;
    QByteArray received;
    QByteArray data;
    QByteArray authReply = "235 2.7.0 Accepted";
    bool inData = false;

    FakeSmtpServer()
    {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = server.nextPendingConnection();
            s->write("220 fake ESMTP\r\n");
            connect(s, &QTcpSocket::readyRead, this, [this, s] { onData(s); });
        });
    }

    void onData(QTcpSocket *s)
    {
        m_buffer += s->readAll();
        for (;;) {
            const int end = m_buffer.indexOf("\r\n");
            if (end < 0)
                return;
            const QByteArray line = m_buffer.left(end);
            m_buffer.remove(0, end + 2);
            received += line + "\n";
            if (inData) {
                if (line == ".") {
                    inData = false;
                    s->write("250 2.0.0 OK queued\r\n");
                } else {
                    data += line + "\r\n";
                }
                continue;
            }
            if (line.startsWith("EHLO"))
                s->write("250-fake\r\n250-AUTH PLAIN LOGIN\r\n250 8BITMIME\r\n");
            else if (line.startsWith("AUTH PLAIN"))
                s->write(authReply + "\r\n");
            else if (line.startsWith("MAIL FROM") || line.startsWith("RCPT TO"))
                s->write("250 OK\r\n");
            else if (line == "DATA") {
                inData = true;
                s->write("354 Go ahead\r\n");
            } else if (line == "QUIT") {
                s->write("221 Bye\r\n");
                s->disconnectFromHost();
            }
        }
    }

    SmtpAccount account() const
    {
        SmtpAccount a;
        a.host = QStringLiteral("127.0.0.1");
        a.port = server.serverPort();
        a.user = QStringLiteral("service@gmail.com");
        a.password = QStringLiteral("abcdefghijklmnop");
        a.tls = false;
        return a;
    }

private:
    QByteArray m_buffer;
};

MailMessage sampleMail()
{
    MailMessage m;
    m.fromAddress = QStringLiteral("service@gmail.com");
    m.fromName = QStringLiteral("BiblioHelper");
    m.toAddress = QStringLiteral("bibliohelpers@gmail.com");
    m.replyTo = QStringLiteral("reader@example.ru");
    m.subject = QStringLiteral("BiblioHelper 1.0.0: сообщение о проблеме — очень длинная тема письма на русском языке");
    m.text = QStringLiteral(".Строка с точкой в начале\nВторая строка\n.");
    m.attachments.push_back({QStringLiteral("journal.txt"), "text/plain; charset=UTF-8", QByteArray(5000, 'x')});
    return m;
}

} // namespace

class MailTest : public QObject
{
    Q_OBJECT

private slots:
    void mimeMessage();
    void dataPayload();
    void sendsThroughSmtp();
    void wrongPassword();
    void noServer();
    void notConfigured();
};

void MailTest::mimeMessage()
{
    const MailMessage m = sampleMail();
    const QByteArray mime = m.toMime(QDateTime(QDate(2026, 11, 29), QTime(9, 5, 7), Qt::OffsetFromUTC, 3 * 3600));
    // Только ASCII, строки не длиннее 78 знаков.
    for (const QByteArray &line : mime.split('\n')) {
        QVERIFY2(line.size() <= 79, line.constData());
        for (char c : line)
            QVERIFY(uchar(c) < 0x80);
    }
    QVERIFY(!mime.contains("\n\n") || mime.contains("\r\n\r\n"));
    QVERIFY(mime.contains("To: bibliohelpers@gmail.com\r\n"));
    QVERIFY(mime.contains("Reply-To: reader@example.ru\r\n"));
    QVERIFY(mime.contains("From: BiblioHelper <service@gmail.com>\r\n"));
    QVERIFY(mime.contains("Date: Sun, 29 Nov 2026 09:05:07 +0300\r\n"));
    QVERIFY(mime.contains("filename=\"journal.txt\""));

    // Тема в кодировке RFC 2047 читается обратно целиком.
    const int start = mime.indexOf("Subject: ") + 9;
    const int end = mime.indexOf("\r\nDate:");
    QString subject;
    for (QByteArray part : mime.mid(start, end - start).split(' ')) {
        part = part.trimmed();
        QVERIFY(part.startsWith("=?UTF-8?B?") && part.endsWith("?="));
        subject += QString::fromUtf8(QByteArray::fromBase64(part.mid(10, part.size() - 12)));
    }
    QCOMPARE(subject, m.subject);

    QCOMPARE(MailMessage::encodeHeader(QStringLiteral("Plain")), QByteArray("Plain"));
    QVERIFY(bh::core::looksLikeEmail(QStringLiteral("a.b@mail.ru")));
    QVERIFY(!bh::core::looksLikeEmail(QStringLiteral("8 900 123-45-67")));
    QVERIFY(!bh::core::looksLikeEmail(QStringLiteral("a@b")));
}

void MailTest::dataPayload()
{
    QCOMPARE(bh::core::smtpDataPayload(".a\r\nb\r\n..c\r\n"), QByteArray("..a\r\nb\r\n...c\r\n.\r\n"));
    QCOMPARE(bh::core::smtpDataPayload("x"), QByteArray("x\r\n.\r\n"));
}

void MailTest::sendsThroughSmtp()
{
    FakeSmtpServer server;
    SmtpSender sender;
    QSignalSpy spy(&sender, &SmtpSender::finished);
    const MailMessage mail = sampleMail();
    sender.send(server.account(), mail);
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.at(0).at(0).value<SmtpSender::Error>(), SmtpSender::Error::None);

    QVERIFY(server.received.contains("EHLO bibliohelper\n"));
    const QByteArray plain = QByteArray("\0service@gmail.com\0abcdefghijklmnop", 35).toBase64();
    QVERIFY(server.received.contains("AUTH PLAIN " + plain + "\n"));
    QVERIFY(server.received.contains("MAIL FROM:<service@gmail.com>\n"));
    QVERIFY(server.received.contains("RCPT TO:<bibliohelpers@gmail.com>\n"));
    // Текст письма дошёл и раскодируется.
    const QByteArray d = server.data;
    const int body = d.indexOf("Content-Transfer-Encoding: base64\r\n\r\n") + 37;
    const QByteArray b64 = d.mid(body, d.indexOf("\r\n\r\n--", body) - body).replace("\r\n", "");
    QCOMPARE(QString::fromUtf8(QByteArray::fromBase64(b64)), QStringLiteral(".Строка с точкой в начале\r\nВторая строка\r\n."));
}

void MailTest::wrongPassword()
{
    FakeSmtpServer server;
    server.authReply = "535 5.7.8 Username and Password not accepted";
    SmtpSender sender;
    QSignalSpy spy(&sender, &SmtpSender::finished);
    sender.send(server.account(), sampleMail());
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.at(0).at(0).value<SmtpSender::Error>(), SmtpSender::Error::Auth);
    QVERIFY(sender.lastDetails().startsWith(QStringLiteral("535")));
    QVERIFY(!server.received.contains("MAIL FROM"));
}

void MailTest::noServer()
{
    QTcpServer closed;
    closed.listen(QHostAddress::LocalHost);
    SmtpAccount account = FakeSmtpServer().account();
    account.port = closed.serverPort();
    closed.close();
    SmtpSender sender;
    QSignalSpy spy(&sender, &SmtpSender::finished);
    sender.send(account, sampleMail());
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.at(0).at(0).value<SmtpSender::Error>(), SmtpSender::Error::NoConnection);
}

void MailTest::notConfigured()
{
    SmtpSender sender;
    QSignalSpy spy(&sender, &SmtpSender::finished);
    sender.send(SmtpAccount(), sampleMail());
    QVERIFY(spy.wait(1000));
    QCOMPARE(spy.at(0).at(0).value<SmtpSender::Error>(), SmtpSender::Error::NotConfigured);
    // Ящик из сборки: сервер всегда Gmail, порт 465 с TLS.
    const SmtpAccount a = bh::core::SupportMail::account();
    QCOMPARE(a.host, QStringLiteral("smtp.gmail.com"));
    QCOMPARE(a.port, quint16(465));
    QVERIFY(a.tls);
}

QTEST_GUILESS_MAIN(MailTest)
#include "test_mail.moc"
