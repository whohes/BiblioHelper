#pragma once

#include "fund_sheet.h"

#include <QString>
#include <QVector>

namespace bh::core {

// Список литературы на списание — новый XLSX-файл (QXlsx) по образцу,
// принятому в библиотеках:
//
//                               СПИСОК
//   литературы на списание по инвентарной книге <библиотека> <год>
//   № п/п | Автор книги и название | Инв. № | Кол-во | Цена | Год | Отдел
//
// Каждый экземпляр — отдельная строка; «Год» — год издания книги.
// Внизу итог: число экземпляров и сумма. Готов к печати: книжная A4
// по ширине, шапка таблицы повторяется на каждой странице.
struct WithdrawalReport
{
    QString libraryName;   // «Победовской библиотеки-фил. №16» (из настроек)
    int year = 0;          // год списания в шапке; 0 — без года
    QVector<int> records;  // индексы записей листа, в порядке строк списка

    // Сохраняет файл атомарно (QSaveFile). Записи без выбытия пропускаются.
    bool write(const QString &path, const FundSheet &sheet, QString *error = nullptr) const;

    // Вторая строка шапки: «литературы на списание по инвентарной книге …».
    QString subtitle() const;

    static QString sheetName();
    static QStringList columnTitles();
};

} // namespace bh::core
