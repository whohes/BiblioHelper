#include "write_off_dialog.h"

#include "core/app_settings.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QVBoxLayout>

namespace bh::ui {

WriteOffDialog::WriteOffDialog(int copies, int defaultYear, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Список на списание"));
    setMinimumWidth(560);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);

    auto *intro = new QLabel(
        QStringLiteral("В список войдёт %1 экз. Шапка будет такой:\n"
                       "«Список литературы на списание по инвентарной книге <библиотека> <год>».")
            .arg(copies),
        this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    layout->addSpacing(8);

    auto *form = new QFormLayout;
    m_library = new QLineEdit(core::AppSettings::libraryName(), this);
    m_library->setPlaceholderText(QStringLiteral("Например: Победовской библиотеки-фил. №16"));
    m_library->setCursorPosition(0);
    form->addRow(QStringLiteral("Библиотека:"), m_library);
    m_year = new QSpinBox(this);
    m_year->setRange(1900, 2200);
    m_year->setValue(defaultYear);
    m_year->setMinimumWidth(110);
    form->addRow(QStringLiteral("Год:"), m_year);
    layout->addLayout(form);

    auto *hint = new QLabel(QStringLiteral("Название запоминается. Его можно изменить и в «Настройках»."), this);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("emptyState"));
    layout->addWidget(hint);

    auto *buttons = new QDialogButtonBox(this);
    auto *ok = buttons->addButton(QStringLiteral("Сохранить список…"), QDialogButtonBox::AcceptRole);
    ok->setProperty("primary", true);
    ok->style()->unpolish(ok);
    ok->style()->polish(ok);
    ok->setDefault(true);
    buttons->addButton(QStringLiteral("Отмена"), QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    if (m_library->text().isEmpty())
        m_library->setFocus();
}

QString WriteOffDialog::libraryName() const
{
    return m_library->text().simplified();
}

int WriteOffDialog::year() const
{
    return m_year->value();
}

void WriteOffDialog::accept()
{
    if (libraryName().isEmpty()) {
        QMessageBox::information(this, windowTitle(),
                                 QStringLiteral("Укажите название библиотеки — оно пишется в шапке списка."));
        m_library->setFocus();
        return;
    }
    core::AppSettings::setLibraryName(libraryName());
    QDialog::accept();
}

} // namespace bh::ui
