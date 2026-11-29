#pragma once

#include "mail_message.h"

#include <QAbstractSocket>
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QString>

class QSslSocket;
class QTimer;

namespace bh::core {

// Почтовый ящик, через который программа отправляет письма.
struct SmtpAccount
{
    QString host;
    quint16 port = 465;
    QString user;      // он же адрес отправителя
    QString password;  // для Gmail — пароль приложения
    bool tls = true;   // сразу TLS (порт 465); false — только для автотестов

    bool isValid() const { return !host.isEmpty() && !user.isEmpty() && !password.isEmpty(); }
};

// Отправка одного письма по SMTP: TLS на порту 465 и AUTH PLAIN.
// Результат приходит сигналом finished; объект можно использовать повторно.
class SmtpSender : public QObject
{
    Q_OBJECT

public:
    enum class Error {
        None,
        NotConfigured,   // в сборке нет данных служебного ящика
        NoConnection,    // нет интернета или сервер недоступен
        Timeout,
        Tls,             // не удалось установить защищённое соединение
        Auth,            // сервер не принял логин или пароль
        Rejected,        // сервер отказался принять письмо
    };
    Q_ENUM(Error)

    explicit SmtpSender(QObject *parent = nullptr);
    ~SmtpSender() override;

    // Дополнительные корневые сертификаты (к системным).
    void setExtraCaCertificates(const QList<QSslCertificate> &certs) { m_extraCa = certs; }
    void setTimeoutMs(int ms) { m_timeoutMs = ms; }

    void send(const SmtpAccount &account, const MailMessage &message);
    bool isBusy() const { return m_state != State::Idle; }
    void abort();

    // Последний ответ сервера или текст ошибки соединения — для журнала.
    QString lastDetails() const { return m_details; }

signals:
    void finished(bh::core::SmtpSender::Error error);

private:
    enum class State { Idle, Greeting, Ehlo, Auth, MailFrom, RcptTo, Data, Body, Quit };

    void onReadyRead();
    void onReply(int code, const QByteArray &text);
    void onSocketError(QAbstractSocket::SocketError error);
    void write(const QByteArray &line);
    void finish(Error error, const QString &details = {});

    QSslSocket *m_socket = nullptr;
    QTimer *m_timer = nullptr;
    QList<QSslCertificate> m_extraCa;
    int m_timeoutMs = 45000;

    State m_state = State::Idle;
    SmtpAccount m_account;
    QString m_to;
    QByteArray m_payload;
    QByteArray m_buffer;
    QByteArray m_replyText;
    bool m_sslError = false;
    QString m_details;
};

// Точки в начале строк удваиваются, письмо завершается «\r\n.\r\n» (RFC 5321).
QByteArray smtpDataPayload(const QByteArray &mime);

} // namespace bh::core
