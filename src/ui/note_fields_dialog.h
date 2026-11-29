#pragma once

#include <QDialog>

#include <functional>

class QLabel;
class QListWidget;
class QPushButton;

namespace bh::models {
class FundTableModel;
}

namespace bh::ui {

// «Поля для примечаний»: свои поля фонда («Примечание», «Где стоит»).
// Поле — обычный столбец Excel после последнего столбца таблицы, оно есть
// в карточке книги и в таблице. Изменения попадают в файл при «Сохранить».
class NoteFieldsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NoteFieldsDialog(models::FundTableModel *model, QWidget *parent = nullptr);

signals:
    // Поле добавлено, переименовано или убрано (для журнала и таблиц).
    void fieldsChanged(const QString &description);

private:
    void refresh();
    int currentColumn() const;
    void addField();
    void renameField();
    void removeField();

    models::FundTableModel *m_model;
    QListWidget *m_list = nullptr;
    QLabel *m_empty = nullptr;
    QPushButton *m_rename = nullptr;
    QPushButton *m_remove = nullptr;
};

} // namespace bh::ui
