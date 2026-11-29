#include "record_dialog.h"

#include <QDialogButtonBox>
#include <QStyle>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QSpinBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QVBoxLayout>

namespace bh::ui {

namespace {

QString placeholderFor(core::ColumnRole role)
{
    switch (role) {
    case core::ColumnRole::AuthorTitle: return QStringLiteral("Например: Абрамов Ф. Братья и сестры");
    case core::ColumnRole::Inventory: return QStringLiteral("Номер, «б/н» или «бр»");
    case core::ColumnRole::Price: return QStringLiteral("Например: 350 или 2р20к, «б/ц» — без цены");
    case core::ColumnRole::Year: return QStringLiteral("Например: 2018");
    case core::ColumnRole::Department: return QStringLiteral("Шифр отдела, например 84");
    case core::ColumnRole::Mark: return QStringLiteral("Пометка, например *");
    case core::ColumnRole::Note: return QStringLiteral("Своё поле для примечаний");
    default: return {};
    }
}

constexpr int kMaxCopies = 100;

} // namespace

RecordDialog::RecordDialog(const core::FundSheet &sheet, const QVector<QVariant> &values, int excelRow,
                           QWidget *parent)
    : QDialog(parent)
    , m_sheet(sheet)
    , m_original(values)
{
    setWindowTitle(excelRow > 0 ? QStringLiteral("Редактировать книгу") : QStringLiteral("Новая книга"));
    setMinimumWidth(720);

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(12);

    auto *intro = new QLabel(excelRow > 0
                                 ? QStringLiteral("Строка %1 в Excel. Изменения попадут в рабочую копию после «Сохранить» в главном окне.")
                                       .arg(excelRow)
                                 : QStringLiteral("Книга добавится в конец списка. В Excel она попадёт после «Сохранить» в главном окне."),
                             this);
    intro->setWordWrap(true);
    intro->setObjectName(QStringLiteral("emptyState"));
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setVerticalSpacing(10);
    m_form = form;
    m_isNew = excelRow <= 0;
    m_edits.resize(sheet.columns.size());
    for (int c = 0; c < sheet.columns.size(); ++c)
        addEditRow(c, values.value(c));
    layout->addLayout(form);
    if (m_copies)
        updateCopies();

    m_warning = new QLabel(this);
    m_warning->setWordWrap(true);
    m_warning->setObjectName(QStringLiteral("warningLabel"));
    m_warning->hide();
    layout->addWidget(m_warning);

    auto *buttons = new QDialogButtonBox(this);
    auto *addField = buttons->addButton(QStringLiteral("Добавить поле…"), QDialogButtonBox::ResetRole);
    addField->setToolTip(QStringLiteral("Своё поле для примечаний, например «Где стоит». "
                                        "В Excel оно станет отдельным столбцом."));
    addField->setMinimumHeight(44);
    addField->setAutoDefault(false);
    addField->hide();  // пока не задан setAddField()
    m_addFieldButton = addField;
    connect(addField, &QPushButton::clicked, this, &RecordDialog::onAddField);
    auto *save = buttons->addButton(QStringLiteral("Сохранить"), QDialogButtonBox::AcceptRole);
    auto *cancel = buttons->addButton(QStringLiteral("Отмена"), QDialogButtonBox::RejectRole);
    save->setProperty("primary", true);
    save->style()->unpolish(save);
    save->style()->polish(save);
    for (auto *b : {save, cancel})
        b->setMinimumHeight(44);
    save->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const int author = sheet.columnIndex(core::ColumnRole::AuthorTitle);
    if (author >= 0 && m_edits.at(author))
        m_edits.at(author)->setFocus();
}

void RecordDialog::addEditRow(int c, const QVariant &value)
{
    const core::FundColumn &column = m_sheet.columns.at(c);
    if (column.excelColumn <= 0 || column.role == core::ColumnRole::Status)
        return;  // вычисляемые столбцы; «Статус» меняется выбытием
    // Новая книга: количество задаёт «Экземпляров» (у каждой строки — 1).
    if (m_isNew && column.role == core::ColumnRole::Quantity)
        return;
    auto *edit = new QLineEdit(core::displayText(value), this);
    edit->setMinimumHeight(38);
    edit->setPlaceholderText(placeholderFor(column.role));
    if (column.role == core::ColumnRole::AuthorTitle)
        edit->setMinimumWidth(520);
    m_edits[c] = edit;
    m_form->addRow(column.title + QLatin1Char(':'), edit);
    if (column.role != core::ColumnRole::Inventory)
        return;
    connect(edit, &QLineEdit::textChanged, this, &RecordDialog::updateWarning);
    if (!m_isNew || m_copies)
        return;

    // Новая книга из нескольких экземпляров: по строке Excel на экземпляр.
    // Поле «Экземпляров» и номера экземпляров — сразу под инв. №.
    auto *copiesRow = new QHBoxLayout;
    m_copies = new QSpinBox(this);
    m_copies->setRange(1, kMaxCopies);
    m_copies->setValue(1);
    m_copies->setMinimumHeight(38);
    m_copies->setMinimumWidth(100);
    m_copiesHint = new QLabel(this);
    m_copiesHint->setWordWrap(true);
    m_copiesHint->setObjectName(QStringLiteral("emptyState"));
    copiesRow->addWidget(m_copies);
    copiesRow->addWidget(m_copiesHint, 1);
    m_form->addRow(QStringLiteral("Экземпляров:"), copiesRow);
    m_copiesRow = m_form->rowCount() - 1;
    connect(m_copies, QOverload<int>::of(&QSpinBox::valueChanged), this, &RecordDialog::updateCopies);
    connect(edit, &QLineEdit::textChanged, this, &RecordDialog::updateCopies);
}

void RecordDialog::setAddField(AddField addField)
{
    m_addField = std::move(addField);
    m_addFieldButton->setVisible(bool(m_addField));
}

void RecordDialog::onAddField()
{
    if (!m_addField)
        return;
    QString title;
    for (;;) {
        bool ok = false;
        title = QInputDialog::getText(this, QStringLiteral("Новое поле"),
                                      QStringLiteral("Название поля для примечаний, например «Где стоит».\n"
                                                     "Поле появится у всех книг этого фонда, а в Excel — "
                                                     "новым столбцом."),
                                      QLineEdit::Normal, title, &ok).simplified();
        if (!ok || title.isEmpty())
            return;
        QString error;
        const int column = m_addField(title, &error);
        if (column >= 0) {
            m_edits.resize(m_sheet.columns.size());
            addEditRow(column, {});
            if (m_edits.value(column))
                m_edits.at(column)->setFocus();
            return;
        }
        QMessageBox::warning(this, QStringLiteral("Новое поле"), error);
    }
}

int RecordDialog::copyCount() const
{
    return m_copies ? m_copies->value() : 1;
}

QString RecordDialog::inventoryText(int copy) const
{
    if (copy == 0) {
        const int inv = m_sheet.columnIndex(core::ColumnRole::Inventory);
        return inv >= 0 && m_edits.value(inv) ? m_edits.at(inv)->text().trimmed() : QString();
    }
    return copy - 1 < m_copyInventory.size() ? m_copyInventory.at(copy - 1)->text().trimmed() : QString();
}

void RecordDialog::updateCopies()
{
    if (!m_copies)
        return;
    const int count = m_copies->value();
    const int inv = m_sheet.columnIndex(core::ColumnRole::Inventory);
    const bool hasInventory = inv >= 0 && m_edits.value(inv);

    // Поля инв. № для экземпляров 2…N.
    while (m_copyInventory.size() > count - 1) {
        m_form->removeRow(m_copyInventory.takeLast());
        m_copyEdited.removeLast();
    }
    if (hasInventory) {
        while (m_copyInventory.size() < count - 1) {
            auto *edit = new QLineEdit(this);
            edit->setMinimumHeight(38);
            const int index = m_copyInventory.size();
            m_copyInventory.push_back(edit);
            m_copyEdited.push_back(false);
            m_form->insertRow(m_copiesRow + 1 + index, QStringLiteral("Инв. № экз. %1:").arg(index + 2), edit);
            connect(edit, &QLineEdit::textEdited, this, [this, index] {
                m_copyEdited[index] = true;
                updateCopies();
            });
            connect(edit, &QLineEdit::textChanged, this, &RecordDialog::updateWarning);
        }
        // Подряд идущие номера; поправленные вручную не трогаем, а следующие
        // считаем уже от них.
        QVariant previous = core::valueFromInput(inventoryText(0), core::ColumnRole::Inventory);
        for (int i = 0; i < m_copyInventory.size(); ++i) {
            if (!m_copyEdited.at(i)) {
                const QString next = previous.isValid() ? core::displayText(core::nextInventoryNumber(previous))
                                                        : QString();
                if (m_copyInventory.at(i)->text() != next)
                    m_copyInventory.at(i)->setText(next);
            }
            previous = core::valueFromInput(m_copyInventory.at(i)->text(), core::ColumnRole::Inventory);
        }
    }
    m_copiesHint->setText(count > 1 ? QStringLiteral("Строк в Excel: %1, по одной на экземпляр").arg(count)
                                    : QStringLiteral("Если экземпляров несколько, укажите сколько"));
    m_copiesHint->setToolTip(QStringLiteral("Программа добавит по строке на каждый экземпляр, предложит "
                                            "инвентарные номера подряд и объединит экземпляры в одну книгу."));
    updateWarning();
}

void RecordDialog::setDuplicateCheck(DuplicateCheck check)
{
    m_duplicateCheck = std::move(check);
    updateWarning();
}

void RecordDialog::updateWarning()
{
    if (!m_warning)
        return;  // ещё строится форма
    const int inv = m_sheet.columnIndex(core::ColumnRole::Inventory);
    if (!m_duplicateCheck || inv < 0 || !m_edits.at(inv)) {
        m_warning->hide();
        return;
    }
    QStringList lines;
    QSet<QString> seen;
    for (int copy = 0; copy < copyCount(); ++copy) {
        const QString number = inventoryText(copy);
        const QString text = m_duplicateCheck(number);
        if (!text.isEmpty())
            lines << (copyCount() > 1 ? QStringLiteral("Экз. %1: %2").arg(copy + 1).arg(text) : text);
        // Одинаковые номера у экземпляров новой книги (кроме «б/н», «бр»).
        static const QRegularExpression digit(QStringLiteral("\\d"));
        if (number.contains(digit)) {
            if (seen.contains(number))
                lines << QStringLiteral("Экз. %1: номер %2 уже указан у другого экземпляра этой книги.")
                             .arg(copy + 1).arg(number);
            seen.insert(number);
        }
    }
    m_warning->setText(lines.join(QLatin1Char('\n')));
    m_warning->setVisible(!lines.isEmpty());
}

QVector<QVariant> RecordDialog::values() const
{
    QVector<QVariant> result = m_original;
    result.resize(m_sheet.columns.size());
    for (int c = 0; c < m_sheet.columns.size(); ++c) {
        if (!m_edits.at(c))
            continue;
        const QString text = m_edits.at(c)->text();
        // Не трогаем значение, если текст не менялся: число остаётся числом,
        // формула-ссылка — формулой.
        if (text == core::displayText(m_original.value(c)))
            continue;
        result[c] = core::valueFromInput(text, m_sheet.columns.at(c).role, m_original.value(c));
    }
    return result;
}

QVector<QVector<QVariant>> RecordDialog::copies() const
{
    const QVector<QVariant> first = values();
    QVector<QVector<QVariant>> result{first};
    const int inv = m_sheet.columnIndex(core::ColumnRole::Inventory);
    const int number = m_sheet.columnIndex(core::ColumnRole::Number);
    for (int copy = 1; copy < copyCount(); ++copy) {
        QVector<QVariant> values = first;
        if (inv >= 0 && inv < values.size())
            values[inv] = core::valueFromInput(inventoryText(copy), core::ColumnRole::Inventory, first.at(inv));
        // № п/п у каждой строки свой, по порядку.
        if (number >= 0 && number < values.size()) {
            bool ok = false;
            const qlonglong n = first.at(number).toLongLong(&ok);
            if (ok && n > 0)
                values[number] = n + copy;
        }
        result.push_back(values);
    }
    return result;
}

void RecordDialog::accept()
{
    const int author = m_sheet.columnIndex(core::ColumnRole::AuthorTitle);
    if (author >= 0 && m_edits.at(author) && m_edits.at(author)->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Заполните поле «%1».")
                                                      .arg(m_sheet.columns.at(author).title));
        m_edits.at(author)->setFocus();
        return;
    }
    QDialog::accept();
}

} // namespace bh::ui
