#include "note_fields_dialog.h"

#include "models/fund_table_model.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace bh::ui {

namespace {

QString askTitle(QWidget *parent, const QString &windowTitle, const QString &initial, bool *ok)
{
    return QInputDialog::getText(parent, windowTitle,
                                 QStringLiteral("Название поля, например «Примечание» или «Где стоит»:"),
                                 QLineEdit::Normal, initial, ok)
        .simplified();
}

} // namespace

NoteFieldsDialog::NoteFieldsDialog(models::FundTableModel *model, QWidget *parent)
    : QDialog(parent)
    , m_model(model)
{
    setWindowTitle(QStringLiteral("Поля для примечаний"));
    setMinimumWidth(640);

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(12);

    auto *intro = new QLabel(
        QStringLiteral("Свои поля этого фонда, например «Примечание» или «Где стоит». Они есть в карточке "
                       "каждой книги и в таблице, а в Excel хранятся отдельными столбцами справа от таблицы.\n"
                       "В файл изменения попадут после «Сохранить» в главном окне."),
        this);
    intro->setWordWrap(true);
    intro->setObjectName(QStringLiteral("emptyState"));
    layout->addWidget(intro);

    m_list = new QListWidget(this);
    m_list->setMinimumHeight(180);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_list, 1);
    m_empty = new QLabel(QStringLiteral("Своих полей пока нет. Нажмите «Добавить поле…»."), this);
    m_empty->setObjectName(QStringLiteral("emptyState"));
    layout->addWidget(m_empty);

    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("Добавить поле…"), this);
    m_rename = new QPushButton(QStringLiteral("Переименовать…"), this);
    m_remove = new QPushButton(QStringLiteral("Удалить"), this);
    m_remove->setToolTip(QStringLiteral("Удалить можно только пустое поле: чтобы ничего не потерять"));
    add->setProperty("primary", true);
    add->style()->unpolish(add);
    add->style()->polish(add);
    for (auto *b : {add, m_rename, m_remove}) {
        b->setMinimumHeight(40);
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    row->addStretch(1);
    layout->addLayout(row);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setText(QStringLiteral("Готово"));
    buttons->button(QDialogButtonBox::Close)->setMinimumHeight(44);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    layout->addWidget(buttons);

    connect(add, &QPushButton::clicked, this, &NoteFieldsDialog::addField);
    connect(m_rename, &QPushButton::clicked, this, &NoteFieldsDialog::renameField);
    connect(m_remove, &QPushButton::clicked, this, &NoteFieldsDialog::removeField);
    connect(m_list, &QListWidget::currentRowChanged, this, [this] {
        m_rename->setEnabled(currentColumn() >= 0);
        m_remove->setEnabled(currentColumn() >= 0);
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, &NoteFieldsDialog::renameField);
    refresh();
}

void NoteFieldsDialog::refresh()
{
    const int keep = currentColumn();
    m_list->clear();
    const auto &sheet = m_model->sheet();
    for (int c : sheet.noteColumns()) {
        const int filled = m_model->filledCount(c);
        QString text = sheet.columns.at(c).title;
        text += filled > 0 ? QStringLiteral("  —  заполнено у %1 экз.").arg(filled) : QStringLiteral("  —  пустое");
        if (!sheet.columns.at(c).inFile)
            text += QStringLiteral(", не сохранено");
        auto *item = new QListWidgetItem(text, m_list);
        item->setData(Qt::UserRole, c);
        if (c == keep)
            m_list->setCurrentItem(item);
    }
    if (!m_list->currentItem() && m_list->count() > 0)
        m_list->setCurrentRow(m_list->count() - 1);
    m_list->setVisible(m_list->count() > 0);
    m_empty->setVisible(m_list->count() == 0);
    m_rename->setEnabled(currentColumn() >= 0);
    m_remove->setEnabled(currentColumn() >= 0);
}

int NoteFieldsDialog::currentColumn() const
{
    const QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    return item ? item->data(Qt::UserRole).toInt() : -1;
}

void NoteFieldsDialog::addField()
{
    QString title;
    for (;;) {
        bool ok = false;
        title = askTitle(this, QStringLiteral("Новое поле"), title, &ok);
        if (!ok || title.isEmpty())
            return;
        const QString error = m_model->noteTitleError(title);
        if (error.isEmpty())
            break;
        QMessageBox::warning(this, QStringLiteral("Новое поле"), error);
    }
    const int column = m_model->addNoteColumn(title);
    if (column < 0)
        return;
    emit fieldsChanged(QStringLiteral("Добавлено поле «%1»").arg(title));
    refresh();
    for (int i = 0; i < m_list->count(); ++i) {
        if (m_list->item(i)->data(Qt::UserRole).toInt() == column)
            m_list->setCurrentRow(i);
    }
}

void NoteFieldsDialog::renameField()
{
    const int column = currentColumn();
    if (column < 0)
        return;
    const QString old = m_model->sheet().columns.at(column).title;
    QString title = old;
    for (;;) {
        bool ok = false;
        title = askTitle(this, QStringLiteral("Переименовать поле"), title, &ok);
        if (!ok || title.isEmpty() || title == old)
            return;
        const QString error = m_model->noteTitleError(title, column);
        if (error.isEmpty())
            break;
        QMessageBox::warning(this, QStringLiteral("Переименовать поле"), error);
    }
    if (m_model->renameNoteColumn(column, title)) {
        emit fieldsChanged(QStringLiteral("Поле «%1» переименовано в «%2»").arg(old, title));
        refresh();
    }
}

void NoteFieldsDialog::removeField()
{
    const int column = currentColumn();
    if (column < 0)
        return;
    const QString title = m_model->sheet().columns.at(column).title;
    const int filled = m_model->filledCount(column);
    if (filled > 0) {
        QMessageBox::information(
            this, QStringLiteral("Удалить поле"),
            QStringLiteral("В поле «%1» уже записано у %2 экз. Чтобы ничего не потерять, удалить можно только "
                           "пустое поле.\n\nЕсли записи не нужны, сотрите их в карточках книг или удалите "
                           "столбец в Excel.").arg(title).arg(filled));
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("Удалить поле"),
                              QStringLiteral("Удалить пустое поле «%1»?").arg(title))
        != QMessageBox::Yes)
        return;
    if (m_model->removeNoteColumn(column)) {
        emit fieldsChanged(QStringLiteral("Удалено пустое поле «%1»").arg(title));
        refresh();
    }
}

} // namespace bh::ui
