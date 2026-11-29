#pragma once

#include "smtp_sender.h"

namespace bh::core::SupportMail {

// Служебный ящик, через который «Сообщить о проблеме» отправляет письма
// на AppSettings::supportEmail(). Логин и пароль приложения задаются при сборке
// (BIBLIOHELPER_SMTP_USER и BIBLIOHELPER_SMTP_PASSWORD, в CI — секреты GitHub)
// и в программе хранятся не открытым текстом. Без них account().isValid() == false.
SmtpAccount account();

} // namespace bh::core::SupportMail
