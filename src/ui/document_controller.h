#pragma once

#include "core/action_log.h"
#include "core/import_layout.h"
#include "core/work_copy.h"
#include "io/xlsx_workbook.h"
#include "models/fund_filter_proxy.h"
#include "models/fund_table_model.h"

#include <QDateTime>
#include <QObject>
#include <QSet>
#include <QTimer>

class QTableView;

namespace bh::ui {

class FundTablePage;
class MainWindow;

// Связывает кнопки главного окна с файлом фонда: открыть, сохранить,
// правка, выбытие, отчёт. Программа правит сам файл, который открыл
// пользователь; при открытии и закрытии его копия уходит в резервные копии.
// Обе вкладки («Книги» и «Выбывшие») показывают одну модель через
// разные фильтры: действующие и выбывшие экземпляры.
class DocumentController : public QObject
{
    Q_OBJECT

public:
    explicit DocumentController(MainWindow *window);

    // Открыть файл без диалога (например, переданный в командной строке).
    bool openFile(const QString &path);
    // При запуске: открыть фонд, с которым работали в прошлый раз (и тот же лист).
    void openLastFund();
    // Закрытие фонда (выход из программы, открытие другого файла):
    // резервная копия «при закрытии», если файл изменился.
    void closeDocument();

private slots:
    void open();
    void save();
    void saveAs();
    void showColumnFilter(FundTablePage *page, models::FundFilterProxy *proxy, int column,
                          const QPoint &globalPos);
    void addBook();
    void editNoteFields();
    void editSelected();
    void editRow(int modelRow);
    void finishImport(const QSet<QString> &withdrawnMarks);
    void exportData();
    void restoreVersion(const QString &backupPath);
    void refreshVersions();
    void openBackupFolder();
    void refreshLog();
    void openLogFolder();
    // Сколько действующих и выбывших в файле на диске (для резервных копий).
    void rememberDiskCounts();
    // Читает лист открытой рабочей копии (по настройкам мастера или сам ищет
    // лист с книгами) и показывает его в таблицах.
    void showWorkbook(const core::ImportLayout &layout, const QString &displayName);
    void undo();
    void findBooks(bool afterImport = false);
    void showSettings();
    void switchSheet(const QString &sheet);
    void refreshSheetTabs();
    void reportProblem();
    void mergeSelectedBooks();
    void splitSelectedBooks();
    void withdrawSelected();
    void restoreSelected();
    void createReport();
    // Очистка после отчёта: два подтверждения, резервная копия, перенос в архив.
    void cleanupReported(const QStringList &ids);
    void updateCounts();
    void fitColumns(QTableView *table);
    void updateColumnVisibility();
    void selectRecord(const QString &id);
    QString duplicateInventoryText(const QString &inventory, const QString &exceptId) const;

private:
    bool confirmDiscardChanges();
    // Новое поле для примечаний из карточки книги; -1 — не добавлено (*error — почему).
    int addNoteField(const QString &title, QString *error);
    // После изменения полей: видимость и порядок столбцов в таблицах.
    void noteFieldsChanged(const QString &description);
    // Файл открыт в Excel: просит закрыть его там. false — пользователь отказался.
    bool confirmNotLocked(const QString &path, bool allowAnyway);
    // Правки, сделанные прежней версией программы в «Рабочие файлы», — в файл фонда.
    // *fundPath может смениться (XLS/CSV). false — пользователь отменил открытие.
    bool offerLegacyWorkCopy(const QString &original, QString *fundPath);
    void rememberLastFund();
    // Строки модели, выделенные в таблице (по порядку на экране).
    QVector<int> selectedModelRows(QTableView *table, models::FundFilterProxy *proxy) const;
    QString countText(models::FundFilterProxy *proxy, bool withdrawn) const;
    void showError(const QString &title, const QString &text);
    // Запись в журнал действий для текущего фонда.
    void log(const QString &action, const QString &details, int count = -1);
    // «инв. № 123, «Пушкин А. С. Сказки»» — для журнала.
    QString describeRecord(const QVector<QVariant> &values) const;
    // Несколько экземпляров: первые три и «и ещё N».
    QString describeRows(const QVector<int> &rows) const;

    MainWindow *m_window;
    core::ActionLog m_log;
    bool m_logCurrentOnly = true;
    QStringList m_fundSheets;  // листы файла с книгами (ярлыки внизу окна)
    io::XlsxWorkbook m_workbook;
    QString m_originalPath;
    QString m_workPath;
    int m_diskBooks = -1;
    int m_diskWithdrawn = -1;
    QDateTime m_diskModified;  // время изменения файла, когда программа его читала или писала

    models::FundTableModel *m_model;
    models::FundFilterProxy *m_proxy;           // «Книги»: действующие
    models::FundFilterProxy *m_withdrawnProxy;  // «Выбывшие»
    QTimer m_searchTimer;  // поиск запускается после паузы в наборе
    QString m_pendingSearch;
    bool m_fitWithdrawnPending = false;
};

} // namespace bh::ui
