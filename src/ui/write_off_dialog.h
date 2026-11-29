#pragma once

#include <QDialog>

class QLineEdit;
class QSpinBox;

namespace bh::ui {

// Перед сохранением списка на списание: название библиотеки (из настроек,
// запоминается) и год для шапки «…по инвентарной книге <библиотека> <год>».
class WriteOffDialog : public QDialog
{
    Q_OBJECT

public:
    WriteOffDialog(int copies, int defaultYear, QWidget *parent = nullptr);

    QString libraryName() const;
    int year() const;

protected:
    void accept() override;

private:
    QLineEdit *m_library = nullptr;
    QSpinBox *m_year = nullptr;
};

} // namespace bh::ui
