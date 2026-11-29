#include "smtp_sender.h"

#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>

namespace bh::core {

QByteArray smtpDataPayload(const QByteArray &mime)
{
    QByteArray out;
    out.reserve(mime.size() + 16);
    int start = 0;
    while (start < mime.size()) {
        int end = mime.indexOf("\r\n", start);
        const int next = end < 0 ? mime.size() : end + 2;
        if (mime.at(start) == '.')
            out += '.';
        out += mime.mid(start, next - start);
        start = next;
    }
    if (!out.endsWith("\r\n"))
        out += "\r\n";
    out += ".\r\n";
    return out;
}

SmtpSender::SmtpSender(QObject *parent)
    : QObject(parent)
    , m_socket(new QSslSocket(this))
    , m_timer(new QTimer(this))
{
    qRegisterMetaType<bh::core::SmtpSender::Error>("bh::core::SmtpSender::Error");
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this] { finish(Error::Timeout, QStringLiteral("timeout")); });
    connect(m_socket, &QSslSocket::readyRead, this, &SmtpSender::onReadyRead);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(m_socket, &QAbstractSocket::errorOccurred, this, &SmtpSender::onSocketError);
#else
    connect(m_socket, QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error), this,
            &SmtpSender::onSocketError);
#endif
    connect(m_socket, QOverload<const QList<QSslError> &>::of(&QSslSocket::sslErrors), this,
            [this](const QList<QSslError> &errors) {
                m_sslError = true;
                QStringList texts;
                for (const QSslError &e : errors)
                    texts << e.errorString();
                m_details = texts.join(QStringLiteral("; "));
            });
}

SmtpSender::~SmtpSender() = default;

void SmtpSender::send(const SmtpAccount &account, const MailMessage &message)
{
    if (isBusy())
        abort();
    m_details.clear();
    if (!account.isValid()) {
        // Асинхронно, как и остальные исходы.
        QTimer::singleShot(0, this, [this] { emit finished(Error::NotConfigured); });
        return;
    }
    m_account = account;
    m_to = message.toAddress;
    m_payload = smtpDataPayload(message.toMime());
    m_buffer.clear();
    m_replyText.clear();
    m_sslError = false;
    m_state = State::Greeting;
    m_timer->start(m_timeoutMs);

    if (account.tls) {
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        if (!m_extraCa.isEmpty())
            ssl.addCaCertificates(m_extraCa);
        ssl.setProtocol(QSsl::TlsV1_2OrLater);
        m_socket->setSslConfiguration(ssl);
        m_socket->connectToHostEncrypted(account.host, account.port);
    } else {
        m_socket->connectToHost(account.host, account.port);
    }
}

void SmtpSender::abort()
{
    m_state = State::Idle;
    m_timer->stop();
    m_socket->abort();
}

void SmtpSender::write(const QByteArray &line)
{
    m_socket->write(line);
}

void SmtpSender::onReadyRead()
{
    m_buffer += m_socket->readAll();
    for (;;) {
        const int end = m_buffer.indexOf("\r\n");
        if (end < 0)
            break;
        const QByteArray line = m_buffer.left(end);
        m_buffer.remove(0, end + 2);
        if (m_state == State::Idle)
            continue;
        if (line.size() < 3) {
            finish(Error::Rejected, QString::fromLatin1(line));
            return;
        }
        m_replyText += line.mid(4) + ' ';
        // «250-…» — продолжение ответа, «250 …» — последняя строка.
        if (line.size() > 3 && line.at(3) == '-')
            continue;
        const int code = line.left(3).toInt();
        const QByteArray text = m_replyText.trimmed();
        m_replyText.clear();
        onReply(code, text);
        if (m_state == State::Idle)
            return;
    }
}

void SmtpSender::onReply(int code, const QByteArray &text)
{
    m_details = QStringLiteral("%1 %2").arg(code).arg(QString::fromUtf8(text));
    m_timer->start(m_timeoutMs);
    switch (m_state) {
    case State::Greeting:
        if (code != 220)
            return finish(Error::Rejected, m_details);
        write("EHLO bibliohelper\r\n");
        m_state = State::Ehlo;
        return;
    case State::Ehlo: {
        if (code != 250)
            return finish(Error::Rejected, m_details);
        QByteArray plain;
        plain += '\0';
        plain += m_account.user.toUtf8();
        plain += '\0';
        plain += m_account.password.toUtf8();
        write("AUTH PLAIN " + plain.toBase64() + "\r\n");
        m_state = State::Auth;
        return;
    }
    case State::Auth:
        if (code != 235)
            return finish(Error::Auth, m_details);
        write("MAIL FROM:<" + m_account.user.toUtf8() + ">\r\n");
        m_state = State::MailFrom;
        return;
    case State::MailFrom:
        if (code != 250)
            return finish(Error::Rejected, m_details);
        write("RCPT TO:<" + m_to.toUtf8() + ">\r\n");
        m_state = State::RcptTo;
        return;
    case State::RcptTo:
        if (code != 250 && code != 251)
            return finish(Error::Rejected, m_details);
        write("DATA\r\n");
        m_state = State::Data;
        return;
    case State::Data:
        if (code != 354)
            return finish(Error::Rejected, m_details);
        write(m_payload);
        m_state = State::Body;
        return;
    case State::Body:
        if (code != 250)
            return finish(Error::Rejected, m_details);
        // Письмо принято. QUIT — из вежливости, ответ уже не важен.
        write("QUIT\r\n");
        m_socket->flush();
        m_socket->disconnectFromHost();
        return finish(Error::None, m_details);
    case State::Quit:
    case State::Idle:
        return;
    }
}

void SmtpSender::onSocketError(QAbstractSocket::SocketError error)
{
    if (m_state == State::Idle)
        return;
    const QString text = m_socket->errorString();
    switch (error) {
    case QAbstractSocket::SslHandshakeFailedError:
    case QAbstractSocket::SslInternalError:
    case QAbstractSocket::SslInvalidUserDataError:
        return finish(Error::Tls, m_details.isEmpty() ? text : m_details);
    case QAbstractSocket::RemoteHostClosedError:
        if (m_sslError)
            return finish(Error::Tls, m_details);
        return finish(m_state == State::Greeting ? Error::NoConnection : Error::Rejected, text);
    default:
        if (m_sslError)
            return finish(Error::Tls, m_details);
        return finish(Error::NoConnection, text);
    }
}

void SmtpSender::finish(Error error, const QString &details)
{
    if (m_state == State::Idle)
        return;
    m_state = State::Idle;
    m_timer->stop();
    if (!details.isEmpty())
        m_details = details;
    if (error != Error::None)
        m_socket->abort();
    emit finished(error);
}

} // namespace bh::core
