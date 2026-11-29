#include "support_mail.h"

#include "support_mail_config.h"

#include <array>
#include <cstddef>

namespace bh::core::SupportMail {

namespace {

// Строки из сборки шифруются ещё при компиляции (constexpr), поэтому в .exe
// нет пароля открытым текстом. Это защита от случайного взгляда, а не от
// взлома: поэтому для отправки используется отдельный служебный ящик.
constexpr unsigned char keyByte(std::size_t i)
{
    return static_cast<unsigned char>(0x5A + 31 * i + (i >> 3));
}

template<std::size_t N>
struct Hidden
{
    std::array<unsigned char, N> bytes{};

    constexpr explicit Hidden(const char (&text)[N])
    {
        for (std::size_t i = 0; i < N; ++i)
            bytes[i] = static_cast<unsigned char>(text[i]) ^ keyByte(i);
    }

    QString reveal() const
    {
        QByteArray out(static_cast<int>(N) - 1, Qt::Uninitialized);
        for (std::size_t i = 0; i + 1 < N; ++i)
            out[int(i)] = char(bytes[i] ^ keyByte(i));
        return QString::fromUtf8(out);
    }
};

constexpr Hidden kUser(BH_SMTP_USER);
constexpr Hidden kPassword(BH_SMTP_PASSWORD);

} // namespace

SmtpAccount account()
{
    SmtpAccount a;
    a.host = QStringLiteral(BH_SMTP_HOST);
    a.port = 465;
    a.user = kUser.reveal();
    a.password = kPassword.reveal();
    a.tls = true;
    return a;
}

} // namespace bh::core::SupportMail
