#pragma once

#include "core/fund_sheet.h"

#include <QDialog>

#include <functional>
#include <QVector>

class QFormLayout;
class QLabel;
class QLineEdit;
class QSpinBox;
class QWidget;

namespace bh::ui {

// Форма книги (экземпляра): по полю на каждый столбец листа, крупно.
// Получает копию данных и ничего не меняет сама: результат забирает
// вызывающий код через values() только после «Сохранить».
class RecordDialog : public QDialog
{
    Q_OBJECT

public:
    // excelRow == 0 — новая книга.
    RecordDialog(const core::FundSheet &sheet, const QVector<QVariant> &values, int excelRow,
                 QWidget *parent = nullptr);

    QVector<QVariant> values() const;
    // Новая книга: значения каждого экземпляра (строки Excel). Первый —
    // как values(), у следующих свой инв. № и следующий № п/п.
    QVector<QVector<QVariant>> copies() const;
    int copyCount() const;

    // Кнопка «Добавить поле…»: создаёт поле для примечаний по названию и
    // возвращает индекс нового столбца или -1 (тогда *error — почему).
    using AddField = std::function<int(const QString &title, QString *error)>;
    void setAddField(AddField addField);

    // Подсказка о другом экземпляре с тем же инвентарным номером.
    using DuplicateCheck = std::function<QString(const QString &inventory)>;
    void setDuplicateCheck(DuplicateCheck check);

protected:
    void accept() override;

private:
    void updateWarning();
    void addEditRow(int column, const QVariant &value);
    void onAddField();
    void updateCopies();
    QString inventoryText(int copy) const;  // copy 0 — главное поле


    const core::FundSheet &m_sheet;
    QVector<QVariant> m_original;
    QVector<QLineEdit *> m_edits;  // nullptr для вычисляемых столбцов
    QLabel *m_warning = nullptr;
    QFormLayout *m_form = nullptr;
    bool m_isNew = false;
    DuplicateCheck m_duplicateCheck;
    AddField m_addField;
    QWidget *m_addFieldButton = nullptr;
    // Экземпляры новой книги.
    QSpinBox *m_copies = nullptr;
    int m_copiesRow = -1;  // строка формы с полем «Экземпляров»
    QLabel *m_copiesHint = nullptr;
    QVector<QLineEdit *> m_copyInventory;  // экз. 2, 3…
    QVector<bool> m_copyEdited;            // номер поправили вручную
};

} // namespace bh::ui
