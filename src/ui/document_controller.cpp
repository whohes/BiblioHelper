#include "document_controller.h"

#include "core/import_layout.h"
#include "ui/import_wizard.h"

#include "main_window.h"

#include "core/copy_ids.h"
#include "core/fund_sheet.h"
#include "core/withdrawal_archive.h"
#include "core/withdrawal_report.h"
#include "fund_table_page.h"
#include "note_fields_dialog.h"
#include "record_dialog.h"
#include "withdraw_dialog.h"
#include "write_off_dialog.h"
#include "export_dialog.h"
#include "book_groups_dialog.h"
#include "problem_report_dialog.h"
#include "settings_dialog.h"
#include "core/app_settings.h"
#include "core/book_groups.h"
#include "core/fund_export.h"
#include "io/xlsx_font_colors.h"
#include "filter_header_view.h"
#include "filter_popup.h"

#include <QBuffer>
#include <QPixmap>
#include <QCheckBox>
#include <QCursor>
#include <QSysInfo>
#include <QDesktopServices>
#include <QDir>
#include <QUrl>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QApplication>
#include <QBuffer>
#include <QPixmap>
#include <QLocale>
#include <QMap>
#include <QScreen>
#include <QStatusBar>
#include <QTableView>

namespace bh::ui {

namespace {

const QString kLastDirKey = QStringLiteral("files/lastDirectory");
const QString kExportDirKey = QStringLiteral("files/exportDirectory");
// Рабочие копии прежних версий, о которых уже спрашивали.
const QString kLegacyAskedKey = QStringLiteral("files/legacyWorkCopiesAsked");

bool samePath(const QString &a, const QString &b)
{
    const QString ca = QFileInfo(a).canonicalFilePath();
    const QString cb = QFileInfo(b).canonicalFilePath();
    if (ca.isEmpty() || cb.isEmpty())
        return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
    return ca.compare(cb, Qt::CaseInsensitive) == 0;
}

} // namespace

DocumentController::DocumentController(MainWindow *window)
    : QObject(window)
    , m_window(window)
    , m_model(new models::FundTableModel(this))
    , m_proxy(new models::FundFilterProxy(this))
    , m_withdrawnProxy(new models::FundFilterProxy(this))
{
    m_proxy->setSourceModel(m_model);
    m_proxy->setStatusFilter(models::FundFilterProxy::StatusFilter::Active);
    m_proxy->setGroupBooks(true);
    window->booksTable()->setIconSize(
        QSize(models::FundFilterProxy::kArrowIconSize, models::FundFilterProxy::kArrowIconSize));
    m_withdrawnProxy->setSourceModel(m_model);
    m_withdrawnProxy->setStatusFilter(models::FundFilterProxy::StatusFilter::Withdrawn);

    connect(window, &MainWindow::openRequested, this, &DocumentController::open);
    connect(window, &MainWindow::saveRequested, this, &DocumentController::save);
    connect(window, &MainWindow::saveAsRequested, this, &DocumentController::saveAs);

    m_searchTimer.setSingleShot(true);
    m_searchTimer.setInterval(250);
    connect(window, &MainWindow::searchTextChanged, this, [this](const QString &text) {
        m_pendingSearch = text;
        m_searchTimer.start();
    });
    connect(&m_searchTimer, &QTimer::timeout, this, [this] {
        m_proxy->setSearchText(m_pendingSearch);
        m_withdrawnProxy->setSearchText(m_pendingSearch);
    });
    connect(window, &MainWindow::resetFiltersRequested, this, [this] {
        m_searchTimer.stop();
        for (FundTablePage *page : {m_window->booksPage(), m_window->withdrawnPage()}) {
            page->table()->sortByColumn(-1, Qt::AscendingOrder);
            page->header()->setSortIndicator(-1, Qt::AscendingOrder);
        }
        m_proxy->clearAllFilters();
        m_withdrawnProxy->clearAllFilters();
    });

    const QVector<QPair<FundTablePage *, models::FundFilterProxy *>> views{
        {window->booksPage(), m_proxy}, {window->withdrawnPage(), m_withdrawnProxy}};
    for (const auto &view : views) {
        FundTablePage *page = view.first;
        models::FundFilterProxy *proxy = view.second;
        connect(page->header(), &FilterHeaderView::filterRequested, this,
                [this, page, proxy](int column, const QPoint &pos) { showColumnFilter(page, proxy, column, pos); });
        connect(proxy, &models::FundFilterProxy::filtersChanged, this, &DocumentController::updateCounts);
        connect(proxy, &QAbstractItemModel::rowsInserted, this, &DocumentController::updateCounts);
        connect(proxy, &QAbstractItemModel::rowsRemoved, this, &DocumentController::updateCounts);
        connect(proxy, &QAbstractItemModel::modelReset, this, &DocumentController::updateCounts);
        // Изменённые данные могут выпасть из фильтра: прокси пересчитывает строку сама.
        proxy->setDynamicSortFilter(true);
        connect(page->table(), &QAbstractItemView::doubleClicked, this, [this, proxy](const QModelIndex &index) {
            editRow(proxy->mapToSource(index).row());
        });
    }

    connect(window, &MainWindow::addBookRequested, this, &DocumentController::addBook);
    connect(window, &MainWindow::noteFieldsRequested, this, &DocumentController::editNoteFields);
    connect(window, &MainWindow::editRequested, this, &DocumentController::editSelected);
    connect(window, &MainWindow::undoRequested, this, &DocumentController::undo);
    connect(window, &MainWindow::withdrawRequested, this, &DocumentController::withdrawSelected);
    connect(window, &MainWindow::restoreRequested, this, &DocumentController::restoreSelected);
    connect(window, &MainWindow::reportRequested, this, &DocumentController::createReport);
    connect(window, &MainWindow::exportRequested, this, &DocumentController::exportData);
    connect(window, &MainWindow::restoreVersionRequested, this, &DocumentController::restoreVersion);
    connect(window, &MainWindow::openBackupFolderRequested, this, &DocumentController::openBackupFolder);
    connect(window, &MainWindow::versionsTabShown, this, &DocumentController::refreshVersions);
    connect(window, &MainWindow::logTabShown, this, &DocumentController::refreshLog);
    connect(window, &MainWindow::logScopeChanged, this, [this](bool currentOnly) {
        m_logCurrentOnly = currentOnly;
        refreshLog();
    });
    connect(window, &MainWindow::openLogFolderRequested, this, &DocumentController::openLogFolder);
    connect(window, &MainWindow::settingsRequested, this, &DocumentController::showSettings);
    connect(window, &MainWindow::sheetRequested, this, &DocumentController::switchSheet);
    connect(window, &MainWindow::reportProblemRequested, this, &DocumentController::reportProblem);
    connect(window, &MainWindow::findBooksRequested, this, [this] { findBooks(); });
    connect(window, &MainWindow::mergeBooksRequested, this, &DocumentController::mergeSelectedBooks);
    connect(window, &MainWindow::splitBooksRequested, this, &DocumentController::splitSelectedBooks);
    connect(window, &MainWindow::expandAllBooksToggled, m_proxy, &models::FundFilterProxy::setExpandAll);
    // Синяя стрелка слева в названии книги раскрывает и сворачивает её экземпляры.
    connect(window->booksTable(), &QAbstractItemView::clicked, this, [this](const QModelIndex &index) {
        const int author = m_model->sheet().columnIndex(core::ColumnRole::AuthorTitle);
        if (index.column() != author || !m_proxy->isBookRow(index))
            return;
        QTableView *table = m_window->booksTable();
        const QPoint pos = table->viewport()->mapFromGlobal(QCursor::pos());
        if (pos.x() - table->visualRect(index).left() <= models::FundFilterProxy::kArrowIconSize + 12)
            m_proxy->toggleBook(index);
    });
    // Ширину столбцов «Выбывших» подбираем, когда вкладка видна: до этого у таблицы нет размера.
    connect(window, &MainWindow::withdrawnTabShown, this, [this] {
        if (m_fitWithdrawnPending && m_window->withdrawnPage()->isTableShown()) {
            m_fitWithdrawnPending = false;
            fitColumns(m_window->withdrawnPage()->table());
        }
    });
    connect(m_model, &models::FundTableModel::modifiedChanged, this, [this](bool modified) {
        m_window->setUnsavedChanges(modified);
    });
    connect(m_model, &models::FundTableModel::undoChanged, this,
            [this] { m_window->setUndoText(m_model->undoText()); });
    // Правка цены или выбытие меняют сумму.
    connect(m_model, &QAbstractItemModel::dataChanged, this, &DocumentController::updateCounts);
}

QString DocumentController::duplicateInventoryText(const QString &inventory, const QString &exceptId) const
{
    const int inv = m_model->sheet().columnIndex(core::ColumnRole::Inventory);
    const int author = m_model->sheet().columnIndex(core::ColumnRole::AuthorTitle);
    bool isNumber = false;
    inventory.toLongLong(&isNumber);
    if (inv < 0 || !isNumber)  // «б/н», «бр» повторяются у многих — не предупреждаем
        return {};
    QStringList same;
    for (int r = 0; r < m_model->rowCount() && same.size() < 3; ++r) {
        const QModelIndex index = m_model->index(r, inv);
        if (index.data().toString() == inventory && index.data(models::FundTableModel::IdRole).toString() != exceptId)
            same << QStringLiteral("«%1» (строка %2)")
                        .arg(author >= 0 ? m_model->index(r, author).data().toString().left(50) : QString())
                        .arg(index.data(models::FundTableModel::ExcelRowRole).toInt());
    }
    if (same.isEmpty())
        return {};
    return QStringLiteral("Такой инвентарный номер уже есть: %1. Сохранить всё равно можно.")
        .arg(same.join(QStringLiteral(", ")));
}

void DocumentController::selectRecord(const QString &id)
{
    const int row = m_model->rowForId(id);
    if (row < 0)
        return;
    QModelIndex proxyIndex = m_proxy->mapFromSource(m_model->index(row, 0));
    if (!proxyIndex.isValid() && !m_model->bookIdOf(row).isEmpty()) {
        m_proxy->expandBooks({row});  // экземпляр внутри свёрнутой книги
        proxyIndex = m_proxy->mapFromSource(m_model->index(row, 0));
    }
    QTableView *table = m_window->booksTable();
    if (!proxyIndex.isValid()) {
        m_window->statusBar()->showMessage(
            QStringLiteral("Книга сохранена, но сейчас скрыта поиском или фильтром. «Сбросить фильтры» покажет её."),
            10000);
        return;
    }
    table->selectRow(proxyIndex.row());
    table->scrollTo(proxyIndex, QAbstractItemView::PositionAtCenter);
}

void DocumentController::addBook()
{
    if (!m_workbook.isOpen() || m_model->columnCount() == 0)
        return;
    const core::FundSheet &sheet = m_model->sheet();
    QVector<QVariant> values(sheet.columns.size());
    // Номер по порядку — следующий после самого большого; количество — 1.
    const int number = sheet.columnIndex(core::ColumnRole::Number);
    if (number >= 0) {
        qlonglong max = 0;
        for (const auto &record : sheet.records)
            max = std::max(max, record.values.at(number).toLongLong());
        values[number] = max + 1;
    }
    const int quantity = sheet.columnIndex(core::ColumnRole::Quantity);
    if (quantity >= 0)
        values[quantity] = 1;

    RecordDialog dialog(sheet, values, 0, m_window);
    dialog.setDuplicateCheck([this](const QString &inv) { return duplicateInventoryText(inv, {}); });
    dialog.setAddField([this](const QString &title, QString *error) { return addNoteField(title, error); });
    if (dialog.exec() != QDialog::Accepted)
        return;
    // Каждый экземпляр — своя строка Excel; несколько экземпляров — одна книга.
    const QVector<QVector<QVariant>> copies = dialog.copies();
    const int row = m_model->addRecords(copies, true);
    QStringList described;
    for (const auto &copy : copies)
        described << describeRecord(copy);
    log(QStringLiteral("add"), described.join(QStringLiteral("; ")), copies.size());
    selectRecord(m_model->index(row, 0).data(models::FundTableModel::IdRole).toString());
    m_window->statusBar()->showMessage(
        copies.size() > 1
            ? QStringLiteral("Книга добавлена: %1 экз., по строке на экземпляр. Нажмите «Сохранить», чтобы записать их в Excel.")
                  .arg(copies.size())
            : QStringLiteral("Книга добавлена. Нажмите «Сохранить», чтобы записать её в Excel."),
        10000);
}

int DocumentController::addNoteField(const QString &title, QString *error)
{
    const QString problem = m_model->noteTitleError(title);
    if (!problem.isEmpty()) {
        if (error)
            *error = problem;
        return -1;
    }
    const int column = m_model->addNoteColumn(title);
    if (column < 0) {
        if (error)
            *error = QStringLiteral("Поле не добавлено: файл не открыт.");
        return -1;
    }
    noteFieldsChanged(QStringLiteral("Добавлено поле «%1»").arg(title.simplified()));
    return column;
}

void DocumentController::editNoteFields()
{
    if (!m_workbook.isOpen() || m_model->columnCount() == 0)
        return;
    NoteFieldsDialog dialog(m_model, m_window);
    connect(&dialog, &NoteFieldsDialog::fieldsChanged, this, &DocumentController::noteFieldsChanged);
    dialog.exec();
}

void DocumentController::noteFieldsChanged(const QString &description)
{
    updateColumnVisibility();
    updateCounts();
    log(QStringLiteral("fields"), description);
    m_window->statusBar()->showMessage(
        QStringLiteral("%1. В Excel поле появится после «Сохранить».").arg(description), 10000);
}

QVector<int> DocumentController::selectedModelRows(QTableView *table, models::FundFilterProxy *proxy) const
{
    QVector<int> result;
    if (!table->selectionModel())
        return result;
    QModelIndexList rows = table->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
    for (const QModelIndex &index : qAsConst(rows))
        result.push_back(proxy->mapToSource(index).row());
    return result;
}

void DocumentController::editSelected()
{
    const bool withdrawnTab = m_window->isWithdrawnTabActive();
    QTableView *table = withdrawnTab ? m_window->withdrawnPage()->table() : m_window->booksTable();
    models::FundFilterProxy *proxy = withdrawnTab ? m_withdrawnProxy : m_proxy;
    const QVector<int> rows = selectedModelRows(table, proxy);
    if (rows.size() != 1) {
        QMessageBox::information(m_window, QStringLiteral("Изменить"),
                                 rows.isEmpty() ? QStringLiteral("Сначала щёлкните по строке с книгой, которую нужно изменить.")
                                                : QStringLiteral("Выбрано несколько строк. Выберите одну книгу."));
        return;
    }
    editRow(rows.first());
}

void DocumentController::editRow(int modelRow)
{
    if (modelRow < 0 || modelRow >= m_model->rowCount())
        return;
    // Диалог работает с копией и ID, а не с номером строки: сортировка и
    // фильтры, пока он открыт, не могут подменить книгу.
    const QString id = m_model->index(modelRow, 0).data(models::FundTableModel::IdRole).toString();
    const core::FundRecord record = m_model->sheet().records.at(modelRow);
    RecordDialog dialog(m_model->sheet(), record.values, record.excelRow, m_window);
    dialog.setDuplicateCheck([this, id](const QString &inv) { return duplicateInventoryText(inv, id); });
    dialog.setAddField([this](const QString &title, QString *error) { return addNoteField(title, error); });
    if (dialog.exec() != QDialog::Accepted)
        return;
    const int row = m_model->rowForId(id);
    if (row < 0)
        return;
    const QVector<QVariant> after = dialog.values();
    QStringList changes;
    const core::FundSheet &sheet = m_model->sheet();
    for (int c = 0; c < sheet.columns.size() && c < after.size(); ++c) {
        const QString was = core::displayText(record.values.value(c));
        const QString now = core::displayText(after.at(c));
        if (was != now)
            changes << QStringLiteral("%1: «%2» → «%3»").arg(sheet.columns.at(c).title, was, now);
    }
    if (m_model->updateRecord(row, after)) {
        log(QStringLiteral("edit"),
            QStringLiteral("%1. %2").arg(describeRecord(record.values), changes.join(QStringLiteral("; "))), 1);
        if (!m_model->isWithdrawn(row))
            selectRecord(id);
        m_window->statusBar()->showMessage(QStringLiteral("Изменения внесены. Нажмите «Сохранить», чтобы записать их в Excel."), 10000);
    }
}

void DocumentController::undo()
{
    if (!m_model->canUndo())
        return;
    const QString text = m_model->undoText();
    m_model->undo();
    log(QStringLiteral("undo"), text);
    m_window->statusBar()->showMessage(QStringLiteral("Последнее изменение отменено"), 5000);
}

void DocumentController::showSettings()
{
    SettingsDialog dialog(m_window);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const bool restart = dialog.apply();
    m_log = core::ActionLog();  // папка программы могла смениться
    if (restart) {
        QMessageBox::information(m_window, QStringLiteral("Настройки"),
                                 QStringLiteral("Новый размер интерфейса появится после перезапуска программы."));
    }
    m_window->statusBar()->showMessage(QStringLiteral("Настройки сохранены"), 5000);
}

void DocumentController::reportProblem()
{
    core::ProblemReport report;
    report.appVersion = QApplication::applicationVersion();
    report.system = QStringLiteral("%1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
    report.fund = m_originalPath.isEmpty() ? QString() : QFileInfo(m_originalPath).fileName();
    report.log = m_log.read(200);
    // Снимок окна — до открытия формы, чтобы на нём было то, о чём пишут.
    const QPixmap shot = m_window->grab();
    if (!shot.isNull()) {
        QBuffer png(&report.screenshotPng);
        png.open(QIODevice::WriteOnly);
        shot.save(&png, "PNG");
    }
    ProblemReportDialog dialog(report, m_window);
    connect(&dialog, &ProblemReportDialog::sendFinished, this, [this](bool ok, const QString &details) {
        if (!ok)
            log(QStringLiteral("error"), QStringLiteral("Сообщение о проблеме не отправлено: %1").arg(details));
    });
    dialog.exec();
}

void DocumentController::findBooks(bool afterImport)
{
    if (!m_workbook.isOpen() || m_model->columnCount() == 0)
        return;
    const QVector<QVector<int>> groups = core::suggestBookGroups(m_model->sheet());
    if (groups.isEmpty()) {
        if (!afterImport)
            QMessageBox::information(m_window, QStringLiteral("Одинаковые книги"),
                                     QStringLiteral("Книг, записанных несколькими строками, не найдено: все строки "
                                                    "с одинаковым названием и годом уже объединены."));
        return;
    }
    BookGroupsDialog dialog(m_model->sheet(), groups, m_window);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QVector<QVector<int>> checked = dialog.checkedGroups();
    int copies = 0;
    for (const auto &group : checked)
        copies += group.size();
    const int books = m_model->mergeBooks(checked);
    if (books == 0)
        return;
    log(QStringLiteral("merge"),
        QStringLiteral("Одинаковые книги: %1 книг из %2 экз. (одинаковые название и год)").arg(books).arg(copies),
        copies);
    updateCounts();
    m_window->statusBar()->showMessage(
        QStringLiteral("Объединено %1 книг из %2 экз. Экземпляры раскрываются синей кнопкой-стрелкой слева от названия. "
                       "Нажмите «Сохранить», чтобы запомнить это в файле.")
            .arg(books)
            .arg(copies),
        12000);
}

void DocumentController::mergeSelectedBooks()
{
    if (!m_workbook.isOpen())
        return;
    const QVector<int> rows = m_model->withBookmates(selectedModelRows(m_window->booksTable(), m_proxy));
    if (rows.size() < 2) {
        QMessageBox::information(m_window, QStringLiteral("Объединить в книгу"),
                                 QStringLiteral("Выделите две или больше строк — экземпляры одной книги — и нажмите "
                                                "«Объединить в книгу».\n\nНесколько строк выделяются щелчками с "
                                                "нажатой клавишей Ctrl. Чтобы программа сама нашла книги с одинаковым "
                                                "названием и годом, нажмите «Одинаковые книги…»."));
        return;
    }
    const QString described = describeRows(rows);
    if (m_model->mergeBooks({rows}) == 0)
        return;
    m_proxy->expandBooks({rows.first()});
    log(QStringLiteral("merge"), described, rows.size());
    updateCounts();
    m_window->statusBar()->showMessage(
        QStringLiteral("%1 экз. объединены в одну книгу. Нажмите «Сохранить», чтобы запомнить это в файле.")
            .arg(rows.size()),
        10000);
}

void DocumentController::splitSelectedBooks()
{
    if (!m_workbook.isOpen())
        return;
    QVector<int> rows;
    for (int row : selectedModelRows(m_window->booksTable(), m_proxy)) {
        // Свёрнутая книга — разделить её целиком.
        rows += m_proxy->isCollapsedBook(row) ? m_model->bookRows(m_model->bookIdOf(row)) : QVector<int>{row};
    }
    const QString described = describeRows(rows);
    const int split = m_model->splitBooks(rows);
    if (split == 0) {
        QMessageBox::information(m_window, QStringLiteral("Разделить"),
                                 QStringLiteral("Выделите книгу из нескольких экземпляров (строку с синей кнопкой-стрелкой) "
                                                "или отдельные её экземпляры и нажмите «Разделить»: они станут "
                                                "отдельными книгами."));
        return;
    }
    log(QStringLiteral("split"), described, split);
    updateCounts();
    m_window->statusBar()->showMessage(
        QStringLiteral("Отделено %1 экз.: теперь это отдельные книги.").arg(split), 10000);
}

QString DocumentController::countText(models::FundFilterProxy *proxy, bool withdrawn) const
{
    const core::FundSheet &sheet = m_model->sheet();
    const int price = sheet.columnIndex(core::ColumnRole::Price);
    const auto totals = proxy->totals(price, sheet.columnIndex(core::ColumnRole::Quantity));
    int total = 0;
    for (int r = 0; r < m_model->rowCount(); ++r)
        total += m_model->isWithdrawn(r) == withdrawn ? 1 : 0;

    QString sum;
    if (price >= 0) {
        sum = QStringLiteral(" на сумму %1 руб.").arg(QLocale(QLocale::Russian).toString(totals.sum, 'f', 2));
        if (totals.withoutPrice > 0)
            sum += QStringLiteral(" (без цены: %1)").arg(totals.withoutPrice);
    }
    QString what = withdrawn ? QStringLiteral("выбывших экземпляров") : QStringLiteral("экземпляров");
    if (!withdrawn) {
        // Книги из нескольких экземпляров считаются один раз.
        const int books = core::countBooks(sheet, proxy->shownSourceRows());
        if (books != totals.rows)
            sum = QStringLiteral(" (книг: %1)").arg(QLocale(QLocale::Russian).toString(books)) + sum;
    }
    if (proxy->hasAnyFilter())
        return QStringLiteral("Показано %1 из %2 %3%4. Включены поиск или фильтры — «Сбросить фильтры» покажет все.")
            .arg(totals.rows).arg(total).arg(what, sum);
    if (withdrawn && total == 0)
        return QStringLiteral("Выбывших экземпляров нет. Выбытие оформляется кнопкой «Выбытие» на вкладке «Книги».");
    return QStringLiteral("Всего %1: %2%3").arg(what).arg(total).arg(sum);
}

void DocumentController::updateCounts()
{
    const QVector<QPair<FundTablePage *, models::FundFilterProxy *>> views{
        {m_window->booksPage(), m_proxy}, {m_window->withdrawnPage(), m_withdrawnProxy}};
    for (const auto &view : views) {
        QList<int> filtered;
        for (int c = 0; c < m_model->columnCount(); ++c) {
            if (view.second->isColumnFiltered(c))
                filtered << c;
        }
        view.first->header()->setFilteredColumns(filtered);
        view.first->setCountText(countText(view.second, view.second == m_withdrawnProxy),
                                 view.second->hasAnyFilter());
    }
}

void DocumentController::updateColumnVisibility()
{
    using core::ColumnRole;
    const core::FundSheet &sheet = m_model->sheet();
    QTableView *books = m_window->booksTable();
    QTableView *withdrawn = m_window->withdrawnPage()->table();
    for (int c = 0; c < sheet.columns.size(); ++c) {
        const ColumnRole role = sheet.columns.at(c).role;
        const bool withdrawalInfo = role == ColumnRole::WithdrawDate || role == ColumnRole::WithdrawReason
            || role == ColumnRole::WithdrawNote;
        // «Статус» дублирует дату и причину — он только для Excel.
        books->setColumnHidden(c, withdrawalInfo || role == ColumnRole::Status);
        withdrawn->setColumnHidden(c, role == ColumnRole::Status || role == ColumnRole::Quantity
                                          || role == ColumnRole::Mark);
    }
    // «Выбывшие»: дата, причина и примечание сразу после инв. номера, как в отчёте.
    QHeaderView *header = withdrawn->horizontalHeader();
    int after = header->visualIndex(std::max(sheet.columnIndex(ColumnRole::Inventory),
                                             sheet.columnIndex(ColumnRole::AuthorTitle)));
    for (ColumnRole role : {ColumnRole::WithdrawDate, ColumnRole::WithdrawReason, ColumnRole::WithdrawNote}) {
        const int c = sheet.columnIndex(role);
        if (c < 0 || after < 0)
            continue;
        header->moveSection(header->visualIndex(c), ++after);
    }
    // Поля для примечаний, добавленные сейчас, стоят в конце списка столбцов:
    // на экране показываем их сразу за последним столбцом Excel, как в файле.
    for (QTableView *table : {books, withdrawn}) {
        QHeaderView *h = table->horizontalHeader();
        for (int c = 0; c < sheet.columns.size(); ++c) {
            const core::FundColumn &column = sheet.columns.at(c);
            if (column.role != ColumnRole::Note || column.inFile)
                continue;
            int target = -1;
            for (int other = 0; other < sheet.columns.size(); ++other) {
                const core::FundColumn &o = sheet.columns.at(other);
                if (other != c && o.excelColumn > 0 && o.excelColumn < column.excelColumn && !h->isSectionHidden(other))
                    target = std::max(target, h->visualIndex(other));
            }
            if (target >= 0 && h->visualIndex(c) != target + 1)
                h->moveSection(h->visualIndex(c), h->visualIndex(c) > target ? target + 1 : target);
        }
    }
}

void DocumentController::withdrawSelected()
{
    if (!m_workbook.isOpen() || m_model->columnCount() == 0)
        return;
    if (m_window->isWithdrawnTabActive()) {
        QMessageBox::information(m_window, QStringLiteral("Выбытие"),
                                 QStringLiteral("Выбытие оформляется на вкладке «Книги»: выделите там экземпляры "
                                                "и нажмите «Выбытие».\n\nЧтобы вернуть экземпляр в фонд, выберите его "
                                                "здесь и нажмите «Вернуть в фонд»."));
        return;
    }
    const QVector<int> rows = selectedModelRows(m_window->booksTable(), m_proxy);
    if (rows.isEmpty()) {
        QMessageBox::information(m_window, QStringLiteral("Выбытие"),
                                 QStringLiteral("Сначала выделите в списке экземпляры, которые выбывают.\n\n"
                                                "Несколько строк — щелчками с нажатой клавишей Ctrl, "
                                                "подряд — с клавишей Shift."));
        return;
    }
    // Книгу из нескольких экземпляров целиком не списываем: раскрываем её,
    // чтобы пользователь выделил нужные экземпляры.
    QVector<int> collapsed;
    for (int row : rows) {
        if (m_proxy->isCollapsedBook(row))
            collapsed << row;
    }
    if (!collapsed.isEmpty()) {
        const int copies = m_proxy->shownCopies(collapsed.first()).size();
        m_proxy->expandBooks(collapsed);
        m_window->booksTable()->clearSelection();
        QMessageBox::information(
            m_window, QStringLiteral("Выбытие"),
            collapsed.size() == 1
                ? QStringLiteral("Книга «%1» — это %2 экз. Её экземпляры теперь показаны списком: выделите те, "
                                 "что выбывают, и снова нажмите «Выбытие».")
                      .arg(core::displayText(m_model->sheet().records.at(collapsed.first()).values.value(
                               m_model->sheet().columnIndex(core::ColumnRole::AuthorTitle))))
                      .arg(copies)
                : QStringLiteral("Среди выделенного есть книги из нескольких экземпляров. Их экземпляры теперь "
                                 "показаны списком: выделите те, что выбывают, и снова нажмите «Выбытие»."));
        return;
    }
    WithdrawDialog dialog(m_model->sheet(), rows, m_window);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString described = describeRows(rows);
    const int count = m_model->withdraw(rows, dialog.date(), dialog.reason(), dialog.note());
    QString details = QStringLiteral("%1, причина: %2").arg(dialog.date().toString(QStringLiteral("dd.MM.yyyy")),
                                                           dialog.reason());
    if (!dialog.note().trimmed().isEmpty())
        details += QStringLiteral(", примечание: %1").arg(dialog.note().trimmed());
    log(QStringLiteral("withdraw"), QStringLiteral("%1. %2").arg(details, described), count);
    m_window->booksTable()->clearSelection();
    m_window->statusBar()->showMessage(
        QStringLiteral("Оформлено выбытие %1 экз. Они на вкладке «Выбывшие». "
                       "Нажмите «Сохранить», чтобы записать изменения в Excel.").arg(count),
        12000);
}

void DocumentController::restoreSelected()
{
    QTableView *table = m_window->withdrawnPage()->table();
    const QVector<int> rows = selectedModelRows(table, m_withdrawnProxy);
    if (rows.isEmpty()) {
        QMessageBox::information(m_window, QStringLiteral("Вернуть в фонд"),
                                 QStringLiteral("Сначала выделите в списке выбывших экземпляры, которые нужно вернуть."));
        return;
    }
    const QString described = describeRows(rows);
    const int count = m_model->restore(rows);
    log(QStringLiteral("return"), described, count);
    m_window->statusBar()->showMessage(
        QStringLiteral("Возвращено в фонд: %1 экз. Они снова на вкладке «Книги».").arg(count), 10000);
}

void DocumentController::createReport()
{
    if (!m_workbook.isOpen())
        return;
    QTableView *table = m_window->withdrawnPage()->table();
    QVector<int> rows = selectedModelRows(table, m_withdrawnProxy);
    const bool onlySelected = !rows.isEmpty();
    if (rows.isEmpty()) {
        // Все показанные, в порядке на экране (с учётом сортировки и фильтров).
        for (int r = 0; r < m_withdrawnProxy->rowCount(); ++r)
            rows.push_back(m_withdrawnProxy->mapToSource(m_withdrawnProxy->index(r, 0)).row());
    }
    if (rows.isEmpty()) {
        QMessageBox::information(m_window, QStringLiteral("Сформировать Excel"),
                                 QStringLiteral("В списке выбывших нет экземпляров для отчёта."));
        return;
    }

    // Шапка списка: библиотека (из настроек) и год.
    WriteOffDialog details(rows.size(), QDate::currentDate().year(), m_window);
    if (details.exec() != QDialog::Accepted)
        return;

    QDir reports(core::WorkCopies::reportsDirectory());
    reports.mkpath(QStringLiteral("."));
    const QString suggested = reports.filePath(QStringLiteral("Список на списание %1.xlsx")
                                                   .arg(QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"))));
    QString path = QFileDialog::getSaveFileName(
        m_window,
        onlySelected ? QStringLiteral("Список на списание: выбранные (%1 экз.)").arg(rows.size())
                     : QStringLiteral("Список на списание (%1 экз.)").arg(rows.size()),
        QDir::cleanPath(suggested), QStringLiteral("Файлы Excel (*.xlsx)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().compare(QLatin1String("xlsx"), Qt::CaseInsensitive) != 0)
        path += QStringLiteral(".xlsx");
    if (samePath(path, m_originalPath) || samePath(path, m_workPath)) {
        showError(QStringLiteral("Сформировать Excel"),
                  QStringLiteral("Этот файл — ваш фонд. Список сохраняется в отдельный файл: выберите другое имя."));
        return;
    }

    core::WithdrawalReport report;
    report.libraryName = details.libraryName();
    report.year = details.year();
    report.records = rows;
    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = report.write(path, m_model->sheet(), &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        showError(QStringLiteral("Не удалось сформировать Excel"), error);
        return;
    }

    // ID экземпляров, вошедших в отчёт: очистка работает только по ним.
    QStringList reportedIds;
    for (int row : qAsConst(rows)) {
        if (m_model->isWithdrawn(row))
            reportedIds << m_model->index(row, 0).data(models::FundTableModel::IdRole).toString();
    }

    log(QStringLiteral("report"), QDir::toNativeSeparators(path), reportedIds.size());

    QMessageBox box(m_window);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("Сформировать Excel"));
    box.setText(QStringLiteral("Список на списание сформирован: %1 экз.\n%2\n\n"
                               "Вы хотите очистить выбывшие экземпляры из текущего рабочего списка?")
                    .arg(reportedIds.size())
                    .arg(QDir::toNativeSeparators(path)));
    auto *clean = box.addButton(QStringLiteral("Да, очистить"), QMessageBox::YesRole);
    auto *keep = box.addButton(QStringLiteral("Нет, оставить"), QMessageBox::NoRole);
    box.setDefaultButton(keep);
    auto *openCheck = new QCheckBox(QStringLiteral("Открыть список"), &box);
    box.setCheckBox(openCheck);
    box.exec();
    if (openCheck->isChecked())
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    if (box.clickedButton() == clean)
        cleanupReported(reportedIds);
}

void DocumentController::cleanupReported(const QStringList &ids)
{
    if (ids.isEmpty())
        return;
    QMessageBox confirm(m_window);
    confirm.setIcon(QMessageBox::Warning);
    confirm.setWindowTitle(QStringLiteral("Очистка выбывших"));
    confirm.setText(QStringLiteral(
        "Будет очищено %1 экз. — только те, что вошли в отчёт.\n\n"
        "Их строки перейдут с листа фонда на лист «%2» в том же файле, а на вкладке «Выбывшие» их "
        "больше не будет. Остальные книги не изменятся.\n\n"
        "Перед этим программа сохранит изменения и сделает резервную копию файла. "
        "Отменить очистку кнопкой «Отменить» нельзя, только восстановлением резервной копии.\n\n"
        "Очистить?")
                        .arg(ids.size())
                        .arg(core::archiveSheetName()));
    auto *yes = confirm.addButton(QStringLiteral("Очистить %1 экз.").arg(ids.size()), QMessageBox::AcceptRole);
    auto *no = confirm.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    confirm.setDefaultButton(no);
    confirm.exec();
    if (confirm.clickedButton() != yes)
        return;

    // 1. Несохранённые изменения — в файл, чтобы строки в Excel и в программе совпадали.
    QString error;
    if (m_model->isModified()) {
        save();
        if (m_model->isModified())
            return;  // сохранить не удалось, сообщение уже показано
    }
    // 2. Резервная копия.
    const QString backup = core::WorkCopies::backup(m_workPath, QStringLiteral("перед очисткой"), &error,
                                                    m_diskBooks, m_diskWithdrawn);
    if (backup.isEmpty()) {
        showError(QStringLiteral("Очистка не выполнена"), error);
        return;
    }
    // 3. Перенос в архив и сохранение.
    core::FundSheet sheet = m_model->sheet();
    QVector<int> records;
    for (const QString &id : ids) {
        const int row = m_model->rowForId(id);
        if (row >= 0)
            records << row;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int moved = core::WithdrawalArchive::archive(m_workbook, &sheet, records, &error);
    const bool saved = moved >= 0 && m_workbook.saveAs(m_workPath, &error);
    if (saved)
        m_diskModified = QFileInfo(m_workPath).lastModified();
    QApplication::restoreOverrideCursor();
    if (!saved) {
        // Файл на диске прежний: перечитываем его, чтобы в памяти не осталось полуготовых правок.
        QString reopenError;
        m_workbook.open(m_workPath, &reopenError);
        showError(QStringLiteral("Очистка не выполнена"),
                  QStringLiteral("%1\n\nФайл фонда не изменён. Если он открыт в Excel, закройте его и "
                                 "попробуйте ещё раз.").arg(error));
        return;
    }
    m_model->setSheet(std::move(sheet));
    rememberDiskCounts();
    m_window->setUnsavedChanges(false);
    refreshVersions();
    log(QStringLiteral("cleanup"),
        QStringLiteral("Строки перенесены на лист «%1». Резервная копия до очистки: %2")
            .arg(core::archiveSheetName(), QFileInfo(backup).fileName()),
        moved);
    QMessageBox::information(
        m_window, QStringLiteral("Очистка выбывших"),
        QStringLiteral("Очищено %1 экз. Их строки — на листе «%2» того же файла.\n\nРезервная копия до очистки:\n%3")
            .arg(moved)
            .arg(core::archiveSheetName(), QDir::toNativeSeparators(backup)));
}

void DocumentController::showColumnFilter(FundTablePage *page, models::FundFilterProxy *proxy, int column,
                                          const QPoint &globalPos)
{
    if (column < 0 || column >= m_model->columnCount())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto values = proxy->columnValues(column);
    QApplication::restoreOverrideCursor();

    const models::ColumnCondition condition = proxy->columnCondition(column);
    FilterPopup popup(m_model->sheet().columns.at(column).title, values, proxy->columnFilter(column),
                      proxy->hasColumnFilter(column),
                      proxy->hasColumnCondition(column) ? &condition : nullptr, m_window);
    // Окно — под заголовком столбца, но в пределах экрана.
    popup.adjustSize();
    QPoint pos = globalPos;
    if (const QScreen *screen = QApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        pos.setX(std::min(pos.x(), area.right() - popup.width()));
        pos.setY(std::min(pos.y(), area.bottom() - popup.height()));
        pos.setX(std::max(pos.x(), area.left()));
        pos.setY(std::max(pos.y(), area.top()));
    }
    popup.move(pos);
    if (popup.exec() != QDialog::Accepted)
        return;

    QTableView *table = page->table();
    switch (popup.result()) {
    case FilterPopup::Result::Apply:
        if (popup.allChecked())
            proxy->clearColumnFilter(column);
        else
            proxy->setColumnFilter(column, popup.checkedValues());
        break;
    case FilterPopup::Result::ApplyCondition:
        proxy->setColumnCondition(column, popup.condition());
        break;
    case FilterPopup::Result::Clear:
        proxy->clearColumnFilter(column);
        break;
    case FilterPopup::Result::SortAscending:
        table->sortByColumn(column, Qt::AscendingOrder);
        break;
    case FilterPopup::Result::SortDescending:
        table->sortByColumn(column, Qt::DescendingOrder);
        break;
    case FilterPopup::Result::Cancelled:
        break;
    }
}

void DocumentController::open()
{
    if (!confirmDiscardChanges())
        return;

    QSettings settings;
    const QString startDir = settings.value(kLastDirKey,
                                            QDir::homePath()).toString();
    const QString path = QFileDialog::getOpenFileName(
        m_window, QStringLiteral("Выберите Excel-файл с книжным фондом"), startDir,
        QStringLiteral("Файлы Excel и CSV (*.xlsx *.xls *.csv);;Все файлы (*)"));
    if (path.isEmpty())
        return;
    settings.setValue(kLastDirKey, QFileInfo(path).absolutePath());
    openFile(path);
}

bool DocumentController::openFile(const QString &path)
{
    QString error;
    if (!QFileInfo(path).isFile()) {
        showError(QStringLiteral("Не удалось открыть файл"),
                  QStringLiteral("Файл не найден:\n%1").arg(QDir::toNativeSeparators(path)));
        return false;
    }

    // Правки, сделанные в прошлой версии программы, лежат в рабочей копии.
    QString fundPath = path;
    if (!offerLegacyWorkCopy(path, &fundPath))
        return false;

    // XLS и CSV: данные переносятся в новый файл .xlsx рядом, дальше программа работает с ним.
    bool converted = false;
    if (core::WorkCopies::needsConversion(fundPath)) {
        const QString existing = core::WorkCopies::existingConverted(fundPath);
        const QString target = core::WorkCopies::convertedPath(fundPath);
        const bool xls = QFileInfo(fundPath).suffix().compare(QLatin1String("xls"), Qt::CaseInsensitive) == 0;
        QMessageBox box(m_window);
        box.setIcon(QMessageBox::Information);
        box.setWindowTitle(xls ? QStringLiteral("Старый формат Excel") : QStringLiteral("Файл CSV"));
        QString text = QStringLiteral("%1 Сохранять изменения в таком файле программа не умеет, поэтому перенесёт "
                                      "данные в новый файл Excel:\n%2\n\nДальше программа будет работать с ним. "
                                      "Исходный файл не изменится.")
                           .arg(xls ? QStringLiteral("Это файл Excel 97–2003 (.xls).") : QStringLiteral("Это файл CSV."),
                                QDir::toNativeSeparators(target));
        if (xls)
            text += QStringLiteral("\n\nПереносятся только значения ячеек: шрифты, цвета, ширина столбцов и рамки "
                                   "не переносятся.");
        QPushButton *useExisting = nullptr;
        if (!existing.isEmpty()) {
            text = QStringLiteral("Рядом уже есть файл «%1». Скорее всего, это фонд, перенесённый из «%2» раньше: "
                                  "откройте его, чтобы продолжить работу.\n\nМожно и перенести данные заново. ")
                       .arg(QFileInfo(existing).fileName(), QFileInfo(fundPath).fileName())
                   + text;
            useExisting = box.addButton(QStringLiteral("Открыть «%1»").arg(QFileInfo(existing).fileName()),
                                        QMessageBox::AcceptRole);
        }
        box.setText(text);
        auto *proceed = box.addButton(existing.isEmpty() ? QStringLiteral("Продолжить")
                                                         : QStringLiteral("Перенести заново"),
                                      QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
        box.setDefaultButton(useExisting ? useExisting : proceed);
        box.exec();
        if (useExisting && box.clickedButton() == useExisting) {
            fundPath = existing;
        } else if (box.clickedButton() == proceed) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const bool ok = core::WorkCopies::convertToXlsx(fundPath, target, &error);
            QApplication::restoreOverrideCursor();
            if (!ok) {
                showError(QStringLiteral("Не удалось открыть файл"),
                          QStringLiteral("%1\n\n%2").arg(QDir::toNativeSeparators(path), error));
                return false;
            }
            fundPath = target;
            converted = true;
        } else {
            return false;
        }
    }

    // Если файл открыт в Excel, сохранить его не получится.
    if (!converted && !confirmNotLocked(fundPath, true))
        return false;
    // Файл «только для чтения» (например, скопирован с диска) — программа должна уметь его сохранять.
    QFile::setPermissions(fundPath, QFile::permissions(fundPath) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
    auto dropConverted = [&] {
        if (converted)
            QFile::remove(fundPath);
    };

    // Файл, который программа видит впервые (нет сохранённых настроек чтения),
    // открывается через мастер импорта. Мастер читает свою копию книги, чтобы
    // «Отмена» не закрывала уже открытый документ.
    bool imported = false;
    core::ImportLayout layout;
    QSet<QString> withdrawnMarks;
    {
        io::XlsxWorkbook probe;
        if (!probe.open(fundPath, &error)) {
            dropConverted();
            showError(QStringLiteral("Не удалось открыть файл"),
                      QStringLiteral("Файл «%1» не удалось прочитать как Excel-файл.\n\n%2")
                          .arg(QFileInfo(path).fileName(), error));
            return false;
        }
        layout = core::ImportLayout::load(probe);
        if (!layout.isValid() || !probe.sheetNames().contains(layout.sheet)) {
            ImportWizard wizard(probe, QFileInfo(path).fileName(), m_window);
            if (wizard.exec() != QDialog::Accepted) {
                probe.close();
                dropConverted();
                m_window->statusBar()->showMessage(QStringLiteral("Импорт отменён"), 5000);
                return false;
            }
            layout = wizard.layout();
            withdrawnMarks = wizard.withdrawnMarks();
            imported = true;
        }
    }

    // Прежний фонд закрывается только теперь: до этого открытие можно было отменить.
    if (!samePath(fundPath, m_workPath))
        closeDocument();
    if (!m_workbook.open(fundPath, &error)) {
        dropConverted();
        m_originalPath.clear();
        m_workPath.clear();
        m_model->setSheet({});
        m_window->setWorkFileName({});
        m_window->setUnsavedChanges(false);
        m_window->booksPage()->setMessage(QStringLiteral("Файл не открыт."));
        refreshVersions();
        refreshSheetTabs();
        showError(QStringLiteral("Не удалось открыть файл"),
                  QStringLiteral("Файл «%1» не удалось прочитать как Excel-файл.\n\n%2")
                      .arg(QFileInfo(path).fileName(), error));
        return false;
    }

    m_originalPath = fundPath;
    m_workPath = fundPath;
    m_diskModified = QFileInfo(fundPath).lastModified();
    m_window->setWorkFileName(QFileInfo(fundPath).fileName());
    m_window->setUnsavedChanges(false);

    showWorkbook(layout, QFileInfo(fundPath).fileName());
    const core::FundSheet &sheet = m_model->sheet();

    // Копия файла до любых изменений (если он изменился с прошлой копии).
    QString backupNote;
    if (core::WorkCopies::backup(fundPath, core::WorkCopies::openBackupReason(), &error, m_diskBooks,
                                 m_diskWithdrawn, true)
            .isEmpty())
        backupNote = QStringLiteral(" Резервная копия не сделана: %1").arg(error);
    else
        core::WorkCopies::pruneBackups(fundPath, core::AppSettings::keepSaveBackups());
    refreshVersions();

    const QString where = QDir::toNativeSeparators(fundPath);
    if (imported) {
        log(QStringLiteral("import"),
            QStringLiteral("Лист «%1», названия столбцов в строке %2. Файл: %3%4")
                .arg(layout.sheet)
                .arg(layout.headerRow)
                .arg(where, backupNote),
            sheet.records.size());
    } else {
        log(QStringLiteral("open"), QStringLiteral("Файл: %1%2").arg(where, backupNote), sheet.records.size());
    }
    if (!backupNote.isEmpty())
        m_window->statusBar()->showMessage(backupNote.trimmed());
    rememberLastFund();
    if (imported && m_model->rowCount() > 0) {
        finishImport(withdrawnMarks);
        if (core::AppSettings::offerBookGroupsAfterImport())
            findBooks(true);
    }
    return true;
}

void DocumentController::openLastFund()
{
    const QString path = core::AppSettings::lastFund();
    if (path.isEmpty() || m_workbook.isOpen())
        return;
    if (!QFileInfo(path).isFile()) {
        m_window->statusBar()->showMessage(
            QStringLiteral("Фонд, открытый в прошлый раз, не найден: %1. Откройте файл кнопкой «Открыть Excel».")
                .arg(QDir::toNativeSeparators(path)));
        core::AppSettings::setLastFund({});
        return;
    }
    const QString sheet = core::AppSettings::lastSheet();
    if (!openFile(path))
        return;
    if (sheet.isEmpty() || sheet == m_model->sheet().sheetName || !m_fundSheets.contains(sheet))
        return;
    for (const core::ImportLayout &layout : core::ImportLayout::loadAll(m_workbook)) {
        if (layout.sheet == sheet) {
            switchSheet(sheet);
            return;
        }
    }
}

void DocumentController::closeDocument()
{
    if (m_workPath.isEmpty() || !QFileInfo::exists(m_workPath))
        return;
    QString error;
    if (!core::WorkCopies::backup(m_workPath, core::WorkCopies::closeBackupReason(), &error, m_diskBooks,
                                  m_diskWithdrawn, true)
             .isEmpty())
        core::WorkCopies::pruneBackups(m_workPath, core::AppSettings::keepSaveBackups());
}

void DocumentController::rememberLastFund()
{
    if (!m_workPath.isEmpty())
        core::AppSettings::setLastFund(m_workPath, m_model->sheet().sheetName);
}

bool DocumentController::confirmNotLocked(const QString &path, bool allowAnyway)
{
    while (core::WorkCopies::isLocked(path)) {
        QMessageBox box(m_window);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("Файл открыт в другой программе"));
        box.setText(QStringLiteral("Файл «%1» сейчас открыт в Excel или в другой программе (или он только для "
                                   "чтения). Пока он там открыт, BiblioHelper не сможет сохранить в него "
                                   "изменения.\n\nЗакройте файл в Excel и нажмите «Повторить».")
                        .arg(QFileInfo(path).fileName()));
        auto *retry = box.addButton(QStringLiteral("Повторить"), QMessageBox::AcceptRole);
        QPushButton *anyway = allowAnyway
            ? box.addButton(QStringLiteral("Открыть всё равно"), QMessageBox::DestructiveRole)
            : nullptr;
        box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
        box.setDefaultButton(retry);
        box.exec();
        if (anyway && box.clickedButton() == anyway)
            return true;
        if (box.clickedButton() != retry)
            return false;
    }
    return true;
}

bool DocumentController::offerLegacyWorkCopy(const QString &original, QString *fundPath)
{
    const QString legacy = core::WorkCopies::legacyWorkCopy(original);
    if (legacy.isEmpty())
        return true;
    QSettings settings;
    QStringList asked = settings.value(kLegacyAskedKey).toStringList();
    const QString key = QStringLiteral("%1|%2").arg(QDir::cleanPath(legacy),
                                                    QFileInfo(legacy).lastModified().toString(Qt::ISODate));
    if (asked.contains(key))
        return true;

    const QString when = QFileInfo(legacy).lastModified().toString(QStringLiteral("dd.MM.yyyy HH:mm"));
    QMessageBox box(m_window);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("Правки из рабочей копии"));
    box.setText(QStringLiteral("Раньше программа сохраняла правки не в сам файл, а в рабочую копию:\n%1\n"
                               "(изменена %2, позже файла «%3»).\n\nТеперь программа работает прямо с файлом "
                               "фонда. Перенести правки из рабочей копии в него? Файл до переноса сохранится в "
                               "резервных копиях.")
                    .arg(QDir::toNativeSeparators(legacy), when, QFileInfo(original).fileName()));
    auto *move = box.addButton(QStringLiteral("Перенести правки"), QMessageBox::AcceptRole);
    auto *skip = box.addButton(QStringLiteral("Открыть без них"), QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    box.setDefaultButton(move);
    box.exec();
    if (box.clickedButton() != move && box.clickedButton() != skip)
        return false;
    if (box.clickedButton() == move) {
        QString error;
        QString target = original;
        if (core::WorkCopies::needsConversion(original)) {
            // Рабочая копия XLS/CSV уже в формате .xlsx: она и станет файлом фонда.
            target = core::WorkCopies::convertedPath(original);
            if (!QFile::copy(legacy, target)) {
                showError(QStringLiteral("Правки не перенесены"),
                          QStringLiteral("Не удалось скопировать рабочую копию в %1")
                              .arg(QDir::toNativeSeparators(target)));
                return false;
            }
        } else {
            if (!confirmNotLocked(original, false))
                return false;
            if (core::WorkCopies::backup(original, QStringLiteral("перед переносом правок"), &error).isEmpty()) {
                showError(QStringLiteral("Правки не перенесены"), error);
                return false;
            }
            if (!core::WorkCopies::replaceFile(original, legacy, &error)) {
                showError(QStringLiteral("Правки не перенесены"),
                          QStringLiteral("%1\n\nЕсли файл открыт в Excel, закройте его и откройте ещё раз. "
                                         "Копия файла до переноса — в резервных копиях.")
                              .arg(error));
                return false;
            }
        }
        *fundPath = target;
        log(QStringLiteral("restore"), QStringLiteral("Правки перенесены из рабочей копии %1 в %2")
                                           .arg(QDir::toNativeSeparators(legacy), QDir::toNativeSeparators(target)));
    }
    asked << key;
    settings.setValue(kLegacyAskedKey, asked);
    return true;
}

void DocumentController::showWorkbook(const core::ImportLayout &layout, const QString &displayName)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    core::FundSheet sheet;
    QString readError;
    const bool read = layout.isValid() ? core::FundSheetReader::read(m_workbook, layout, &sheet, &readError)
                                       : core::FundSheetReader::readBestSheet(m_workbook, &sheet, &readError);
    if (read) {
        // Цвет шрифта (ветхие / устаревшие) — отдельным чтением, только для показа.
        core::FundSheetReader::applyFontColors(&sheet, io::readFontColors(m_workPath, sheet.sheetName));
        // Внутренние ID экземпляров: из скрытого листа или новые.
        core::CopyIds::assign(&sheet, core::CopyIds::load(m_workbook));
    }
    QApplication::restoreOverrideCursor();

    m_searchTimer.stop();
    m_proxy->clearAllFilters();
    m_withdrawnProxy->clearAllFilters();
    if (read) {
        const QString sheetName = sheet.sheetName;
        const int headerRow = sheet.headerRow;
        m_model->setSheet(std::move(sheet));
        m_window->booksPage()->showTable(m_proxy);
        m_window->withdrawnPage()->showTable(m_withdrawnProxy);
        updateColumnVisibility();
        fitColumns(m_window->booksTable());
        m_fitWithdrawnPending = true;
        if (m_window->isWithdrawnTabActive())
            emit m_window->withdrawnTabShown();
        updateCounts();
        m_window->statusBar()->showMessage(
            QStringLiteral("Открыт файл «%1», лист «%2», заголовки в строке %3. Папка: %4")
                .arg(displayName, sheetName)
                .arg(headerRow)
                .arg(QDir::toNativeSeparators(QFileInfo(m_workPath).absolutePath())));
    } else {
        m_model->setSheet({});
        m_window->withdrawnPage()->setMessage(QStringLiteral("В файле не найден список книг."));
        m_window->booksPage()->setMessage(
            QStringLiteral("Файл открыт, но список книг в нём не найден.\n\n%1").arg(readError));
        m_window->statusBar()->showMessage(
            QStringLiteral("Открыт файл «%1». Папка: %2")
                .arg(displayName, QDir::toNativeSeparators(QFileInfo(m_workPath).absolutePath())));
    }
    rememberDiskCounts();
    refreshVersions();
    refreshSheetTabs();
}

void DocumentController::refreshSheetTabs()
{
    m_fundSheets.clear();
    if (!m_workbook.isOpen()) {
        m_window->setSheetTabs({}, {});
        return;
    }
    // Листы-фонды: уже настроенные в мастере и те, где программа сама нашла книги.
    QSet<QString> configured;
    for (const core::ImportLayout &layout : core::ImportLayout::loadAll(m_workbook))
        configured.insert(layout.sheet);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const QString &name : m_workbook.sheetNames()) {
        if (m_workbook.isVeryHidden(name) || name.startsWith(QLatin1Char('_')) || name == core::archiveSheetName())
            continue;
        bool fund = configured.contains(name) || name == m_model->sheet().sheetName;
        if (!fund) {
            core::FundSheet detected;
            fund = core::FundSheetReader::read(m_workbook, name, &detected) && !detected.records.isEmpty();
        }
        if (fund)
            m_fundSheets << name;
    }
    QApplication::restoreOverrideCursor();
    m_window->setSheetTabs(m_fundSheets, m_model->sheet().sheetName);
}

void DocumentController::switchSheet(const QString &sheet)
{
    if (!m_workbook.isOpen() || sheet == m_model->sheet().sheetName)
        return;
    if (!confirmDiscardChanges()) {
        m_window->setSheetTabs(m_fundSheets, m_model->sheet().sheetName);  // ярлык обратно
        return;
    }
    const QString fileName = QFileInfo(m_originalPath).fileName();
    for (const core::ImportLayout &layout : core::ImportLayout::loadAll(m_workbook)) {
        if (layout.sheet == sheet) {
            showWorkbook(layout, fileName);
            m_window->setUnsavedChanges(false);
            log(QStringLiteral("open"), QStringLiteral("Лист «%1»").arg(sheet), m_model->rowCount());
            rememberLastFund();
            return;
        }
    }
    // Лист открывается впервые — через мастер импорта, начиная с этого листа.
    ImportWizard wizard(m_workbook, fileName, m_window, sheet);
    if (wizard.exec() != QDialog::Accepted) {
        m_window->setSheetTabs(m_fundSheets, m_model->sheet().sheetName);
        return;
    }
    const core::ImportLayout layout = wizard.layout();
    const QSet<QString> marks = wizard.withdrawnMarks();
    showWorkbook(layout, fileName);
    m_window->setUnsavedChanges(false);
    log(QStringLiteral("import"),
        QStringLiteral("Лист «%1», названия столбцов в строке %2").arg(layout.sheet).arg(layout.headerRow),
        m_model->rowCount());
    rememberLastFund();
    if (m_model->rowCount() > 0) {
        finishImport(marks);
        if (core::AppSettings::offerBookGroupsAfterImport())
            findBooks(true);
    }
    refreshSheetTabs();
}

void DocumentController::finishImport(const QSet<QString> &withdrawnMarks)
{
    // Настройки мастера и ID экземпляров сразу пишем в файл (на скрытый лист):
    // при следующем открытии мастер уже не нужен.
    QString error;
    if (!core::CopyIds::save(m_workbook, m_model->sheet(), &error) || !m_workbook.saveAs(m_workPath, &error)) {
        m_window->statusBar()->showMessage(
            QStringLiteral("Настройки импорта не записаны в файл: %1. Они запишутся при «Сохранить».")
                .arg(error));
    } else {
        m_diskModified = QFileInfo(m_workPath).lastModified();
    }

    // Пометки «нет на месте» → выбытие (отдельное действие для отмены на каждую пометку).
    const QHash<int, QString> marked = core::recordsWithMarks(m_model->sheet(), withdrawnMarks);
    if (marked.isEmpty())
        return;
    QMap<QString, QVector<int>> byMark;
    for (auto it = marked.constBegin(); it != marked.constEnd(); ++it)
        byMark[it.value()].push_back(it.key());
    const QDate today = QDate::currentDate();
    int total = 0;
    QStringList perMark;
    for (auto it = byMark.begin(); it != byMark.end(); ++it) {
        std::sort(it->begin(), it->end());
        const int n = m_model->withdraw(*it, today, core::markWithdrawalReason(),
                                        QStringLiteral("пометка «%1»").arg(it.key()));
        perMark << QStringLiteral("«%1» — %2 экз.").arg(it.key()).arg(n);
        total += n;
    }
    log(QStringLiteral("withdraw"),
        QStringLiteral("%1: %2").arg(core::markWithdrawalReason(), perMark.join(QStringLiteral(", "))), total);
    updateCounts();
    m_window->statusBar()->showMessage(
        QStringLiteral("По пометкам в файле отмечено выбывшими %1 экз. Они на вкладке «Выбывшие». "
                       "Нажмите «Сохранить», чтобы записать это в файл.")
            .arg(total));
}

void DocumentController::fitColumns(QTableView *table)
{
    QHeaderView *header = table->horizontalHeader();
    header->setResizeContentsPrecision(300);  // по первым строкам: быстро на 8000 книг
    table->resizeColumnsToContents();
    const int author = m_model->sheet().columnIndex(core::ColumnRole::AuthorTitle);
    for (int c = 0; c < m_model->columnCount(); ++c) {
        header->setSectionResizeMode(c, QHeaderView::Interactive);
        if (c != author)
            table->setColumnWidth(c, std::min(table->columnWidth(c), 220));
    }
    if (author < 0)
        return;
    // Названию — всё место, что осталось после остальных столбцов,
    // но не меньше 40 % ширины таблицы.
    int others = 0;
    for (int c = 0; c < m_model->columnCount(); ++c) {
        if (c != author && !table->isColumnHidden(c))
            others += table->columnWidth(c);
    }
    const int viewport = table->viewport()->width();
    const int width = std::max({viewport - others - 4, viewport * 2 / 5, 320});
    table->setColumnWidth(author, width);
}

void DocumentController::save()
{
    if (!m_workbook.isOpen())
        return;
    QString error;
    // Файл изменили в Excel, пока он был открыт здесь: при сохранении те изменения пропадут.
    QString backupNote;
    const QFileInfo disk(m_workPath);
    if (disk.exists() && m_diskModified.isValid() && disk.lastModified() != m_diskModified) {
        QMessageBox box(m_window);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("Файл изменён в другой программе"));
        box.setText(QStringLiteral("Файл «%1» изменили в другой программе (например, в Excel) после того, как "
                                   "его открыли здесь. Если сохранить, файл запишется таким, каким его видно в "
                                   "BiblioHelper, и те изменения пропадут (их копия останется в резервных "
                                   "копиях).\n\nЧтобы оставить изменения из Excel, нажмите «Отмена», закройте "
                                   "файл в Excel и откройте его здесь заново.")
                        .arg(disk.fileName()));
        auto *overwrite = box.addButton(QStringLiteral("Сохранить всё равно"), QMessageBox::DestructiveRole);
        auto *cancel = box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
        box.setDefaultButton(cancel);
        box.exec();
        if (box.clickedButton() != overwrite)
            return;
        if (core::WorkCopies::backup(m_workPath, QStringLiteral("перед перезаписью"), &error).isEmpty())
            backupNote = QStringLiteral(" Резервная копия не сделана: %1").arg(error);
    }
    if (!m_model->writeChanges(m_workbook, &error) || !m_workbook.saveAs(m_workPath, &error)) {
        showError(QStringLiteral("Не удалось сохранить"),
                  core::WorkCopies::isLocked(m_workPath)
                      ? QStringLiteral("Файл «%1» открыт в Excel или в другой программе. Закройте его там и нажмите "
                                       "«Сохранить» ещё раз: правки в BiblioHelper не пропадут.\n\n%2")
                            .arg(QFileInfo(m_workPath).fileName(), error)
                      : QStringLiteral("%1\n\nЕсли файл открыт в Excel, закройте его и нажмите «Сохранить» ещё раз.")
                            .arg(error));
        return;
    }
    m_model->markSaved();
    m_diskModified = QFileInfo(m_workPath).lastModified();
    rememberDiskCounts();
    m_window->setUnsavedChanges(false);
    refreshVersions();
    log(QStringLiteral("save"),
        QStringLiteral("В фонде %1 экз., выбывших %2.%3").arg(m_diskBooks).arg(m_diskWithdrawn).arg(backupNote));
    m_window->statusBar()->showMessage(QStringLiteral("Изменения сохранены в файл «%1».%2")
                                           .arg(QFileInfo(m_workPath).fileName(), backupNote),
                                       5000);
}

void DocumentController::rememberDiskCounts()
{
    const core::FundSheet &sheet = m_model->sheet();
    m_diskWithdrawn = 0;
    for (int r = 0; r < sheet.records.size(); ++r)
        m_diskWithdrawn += sheet.isWithdrawn(r) ? 1 : 0;
    m_diskBooks = sheet.records.size() - m_diskWithdrawn;
}

void DocumentController::refreshVersions()
{
    m_window->setVersions(m_workPath.isEmpty() ? QVector<core::WorkCopies::BackupInfo>()
                                               : core::WorkCopies::backups(m_workPath));
}

void DocumentController::openBackupFolder()
{
    if (m_workPath.isEmpty())
        return;
    const QString dir = core::WorkCopies::backupDirectoryFor(m_workPath);
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void DocumentController::restoreVersion(const QString &backupPath)
{
    if (m_workPath.isEmpty() || !QFileInfo::exists(backupPath))
        return;
    const QFileInfo backupInfo(backupPath);
    QString when = backupInfo.lastModified().toString(QStringLiteral("dd.MM.yyyy HH:mm"));
    for (const auto &v : core::WorkCopies::backups(m_workPath)) {
        if (v.path == backupInfo.absoluteFilePath())
            when = v.createdAt.toString(QStringLiteral("dd.MM.yyyy HH:mm"));
    }

    QMessageBox confirm(m_window);
    confirm.setIcon(QMessageBox::Question);
    confirm.setWindowTitle(QStringLiteral("Вернуть версию"));
    QString text = QStringLiteral("Вернуть файл фонда к версии от %1?\n\n"
                                  "Текущий файл программа сначала сохранит резервной копией "
                                  "(«перед восстановлением»), его тоже можно будет вернуть.")
                       .arg(when);
    if (m_model->isModified())
        text += QStringLiteral("\n\nНесохранённые изменения пропадут.");
    confirm.setText(text);
    auto *yes = confirm.addButton(QStringLiteral("Вернуть версию"), QMessageBox::AcceptRole);
    auto *no = confirm.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    confirm.setDefaultButton(no);
    confirm.exec();
    if (confirm.clickedButton() != yes || !confirmNotLocked(m_workPath, false))
        return;

    QString error;
    const QString safety = core::WorkCopies::backup(m_workPath, QStringLiteral("перед восстановлением"), &error,
                                                    m_diskBooks, m_diskWithdrawn);
    if (safety.isEmpty()) {
        showError(QStringLiteral("Версия не возвращена"), error);
        return;
    }
    // Новый файл кладём рядом и подменяем им файл фонда: при ошибке файл остаётся прежним.
    const QString staged = m_workPath + QStringLiteral(".restore");
    QFile::remove(staged);
    m_workbook.close();
    bool ok = QFile::copy(backupPath, staged);
    if (ok) {
        QFile::setPermissions(staged, QFile::permissions(staged) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
        QFile::setPermissions(m_workPath, QFile::permissions(m_workPath) | QFileDevice::WriteOwner
                                              | QFileDevice::WriteUser);
        ok = QFile::remove(m_workPath) && QFile::rename(staged, m_workPath);
    }
    if (!ok) {
        QFile::remove(staged);
        if (!QFileInfo::exists(m_workPath))
            QFile::copy(safety, m_workPath);
        m_workbook.open(m_workPath, &error);
        showError(QStringLiteral("Версия не возвращена"),
                  QStringLiteral("Не удалось заменить файл фонда. Если он открыт в Excel, закройте его и "
                                 "попробуйте ещё раз."));
        return;
    }
    if (!m_workbook.open(m_workPath, &error)) {
        showError(QStringLiteral("Версия не возвращена"), error);
        return;
    }
    m_diskModified = QFileInfo(m_workPath).lastModified();
    showWorkbook(core::ImportLayout::load(m_workbook), QFileInfo(m_originalPath).fileName());
    m_window->setUnsavedChanges(false);
    log(QStringLiteral("restore"),
        QStringLiteral("Возвращена версия от %1. Прежний файл: %2").arg(when, QFileInfo(safety).fileName()));
    m_window->statusBar()->showMessage(
        QStringLiteral("Возвращена версия от %1. Прежний файл сохранён копией «перед восстановлением».").arg(when));
}

void DocumentController::exportData()
{
    if (!m_workbook.isOpen())
        return;
    const core::FundSheet &sheet = m_model->sheet();
    ExportDialog::Counts counts;
    for (int r = 0; r < sheet.records.size(); ++r) {
        if (sheet.isWithdrawn(r))
            ++counts.withdrawnAll;
        else
            ++counts.activeAll;
    }
    counts.activeShown = m_proxy->shownSourceRows().size();
    counts.withdrawnShown = m_withdrawnProxy->shownSourceRows().size();
    ExportDialog::Scope initial = ExportDialog::Scope::ActiveAll;
    if (m_window->isWithdrawnTabActive())
        initial = counts.withdrawnShown != counts.withdrawnAll ? ExportDialog::Scope::WithdrawnShown
                                                               : ExportDialog::Scope::WithdrawnAll;
    else if (counts.activeShown != counts.activeAll)
        initial = ExportDialog::Scope::ActiveShown;

    ExportDialog dialog(sheet, counts, initial, m_window);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const ExportDialog::Scope scope = dialog.scope();

    core::FundExport exporter;
    exporter.title = ExportDialog::scopeTitle(scope);
    exporter.fundName = QFileInfo(m_originalPath).completeBaseName();
    exporter.createdOn = QDate::currentDate();
    exporter.columns = dialog.columns();
    auto shown = [](models::FundFilterProxy *proxy) { return proxy->shownSourceRows(); };
    switch (scope) {
    case ExportDialog::Scope::ActiveShown: exporter.records = shown(m_proxy); break;
    case ExportDialog::Scope::WithdrawnShown: exporter.records = shown(m_withdrawnProxy); break;
    default:
        for (int r = 0; r < sheet.records.size(); ++r) {
            const bool withdrawn = sheet.isWithdrawn(r);
            if (scope == ExportDialog::Scope::Everything || (scope == ExportDialog::Scope::WithdrawnAll) == withdrawn)
                exporter.records.push_back(r);
        }
    }

    const bool csv = dialog.format() == core::FundExport::Format::Csv;
    const QString suffix = csv ? QStringLiteral("csv") : QStringLiteral("xlsx");
    QSettings settings;
    QString dir = settings.value(kExportDirKey).toString();
    if (dir.isEmpty() || !QFileInfo(dir).isDir()) {
        dir = core::WorkCopies::exportDirectory();
        QDir().mkpath(dir);
    }
    const QString suggested = QDir(dir).filePath(QStringLiteral("%1 — %2 %3.%4")
                                                     .arg(exporter.fundName, exporter.title.toLower(),
                                                          QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd")),
                                                          suffix)
                                                     .replace(QLatin1Char('('), QString())
                                                     .replace(QLatin1Char(')'), QString()));
    QString path = QFileDialog::getSaveFileName(
        m_window, QStringLiteral("Сохранить экспорт (%1 экз.)").arg(exporter.records.size()), suggested,
        csv ? QStringLiteral("Файлы CSV (*.csv)") : QStringLiteral("Файлы Excel (*.xlsx)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().compare(suffix, Qt::CaseInsensitive) != 0)
        path += QLatin1Char('.') + suffix;
    if (samePath(path, m_originalPath) || samePath(path, m_workPath)) {
        showError(QStringLiteral("Экспорт"),
                  QStringLiteral("Этот файл — ваш фонд. Экспорт сохраняется в отдельный файл: выберите другое имя."));
        return;
    }
    settings.setValue(kExportDirKey, QFileInfo(path).absolutePath());

    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = exporter.write(path, dialog.format(), sheet, &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        showError(QStringLiteral("Не удалось выгрузить"), error);
        return;
    }
    log(QStringLiteral("export"),
        QStringLiteral("%1, %2: %3")
            .arg(exporter.title, csv ? QStringLiteral("CSV") : QStringLiteral("Excel"), QDir::toNativeSeparators(path)),
        exporter.records.size());
    m_window->statusBar()->showMessage(QStringLiteral("Выгружено %1 экз. в %2")
                                           .arg(exporter.records.size())
                                           .arg(QDir::toNativeSeparators(path)));
    if (dialog.openAfterSave())
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void DocumentController::saveAs()
{
    if (!m_workbook.isOpen())
        return;

    QSettings settings;
    const QString suggested = m_workPath;
    QString path = QFileDialog::getSaveFileName(m_window, QStringLiteral("Сохранить как"), suggested,
                                                QStringLiteral("Файлы Excel (*.xlsx)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().compare(QLatin1String("xlsx"), Qt::CaseInsensitive) != 0)
        path += QStringLiteral(".xlsx");

    if (samePath(path, m_workPath)) {
        save();
        return;
    }

    QString error;
    if (!m_model->writeChanges(m_workbook, &error) || !m_workbook.saveAs(path, &error)) {
        showError(QStringLiteral("Не удалось сохранить"), error);
        return;
    }
    m_model->markSaved();
    log(QStringLiteral("save"), QStringLiteral("Сохранён как %1").arg(QDir::toNativeSeparators(path)));
    settings.setValue(kLastDirKey, QFileInfo(path).absolutePath());
    // Дальше программа работает с новым файлом. Прежний закрывается (с резервной копией).
    closeDocument();
    m_workPath = path;
    m_originalPath = path;
    m_diskModified = QFileInfo(path).lastModified();
    m_window->setWorkFileName(QFileInfo(path).fileName());
    m_window->setUnsavedChanges(false);
    rememberLastFund();
    refreshVersions();
    m_window->statusBar()->showMessage(
        QStringLiteral("Файл сохранён: %1").arg(QDir::toNativeSeparators(path)), 8000);
}

bool DocumentController::confirmDiscardChanges()
{
    if (!m_window->hasUnsavedChanges())
        return true;

    QMessageBox box(m_window);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("Несохранённые изменения"));
    box.setText(QStringLiteral("В фонде есть несохранённые изменения. Что сделать?"));
    auto *saveButton = box.addButton(QStringLiteral("Сохранить"), QMessageBox::AcceptRole);
    auto *discard = box.addButton(QStringLiteral("Не сохранять"), QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    box.setDefaultButton(saveButton);
    box.exec();

    if (box.clickedButton() == saveButton) {
        save();
        return !m_window->hasUnsavedChanges();
    }
    return box.clickedButton() == discard;
}

void DocumentController::showError(const QString &title, const QString &text)
{
    log(QStringLiteral("error"), QStringLiteral("%1: %2").arg(title, QString(text).replace(QLatin1Char('\n'), QLatin1Char(' ')).simplified()));
    QMessageBox::warning(m_window, title, text);
}

void DocumentController::log(const QString &action, const QString &details, int count)
{
    const QString fund = m_originalPath.isEmpty() ? QString() : QFileInfo(m_originalPath).fileName();
    QString text = details.trimmed();
    if (!text.isEmpty())
        text[0] = text.at(0).toUpper();
    m_log.append(action, fund, text, count);
    if (m_window->isLogTabActive())
        refreshLog();
}

QString DocumentController::describeRecord(const QVector<QVariant> &values) const
{
    const core::FundSheet &sheet = m_model->sheet();
    QStringList parts;
    const int inventory = sheet.columnIndex(core::ColumnRole::Inventory);
    if (inventory >= 0) {
        const QString inv = core::displayText(values.value(inventory));
        parts << (inv.isEmpty() ? QStringLiteral("без инв. №") : QStringLiteral("инв. № %1").arg(inv));
    }
    const int author = sheet.columnIndex(core::ColumnRole::AuthorTitle);
    if (author >= 0) {
        QString title = core::displayText(values.value(author));
        if (title.size() > 60)
            title = title.left(58).trimmed() + QStringLiteral("…");
        if (!title.isEmpty())
            parts << QStringLiteral("«%1»").arg(title);
    }
    return parts.join(QStringLiteral(", "));
}

QString DocumentController::describeRows(const QVector<int> &rows) const
{
    const core::FundSheet &sheet = m_model->sheet();
    QStringList parts;
    for (int i = 0; i < rows.size() && i < 3; ++i) {
        if (rows.at(i) >= 0 && rows.at(i) < sheet.records.size())
            parts << describeRecord(sheet.records.at(rows.at(i)).values);
    }
    QString text = parts.join(QStringLiteral("; "));
    if (rows.size() > 3)
        text += QStringLiteral(" и ещё %1 экз.").arg(rows.size() - 3);
    return text;
}

void DocumentController::refreshLog()
{
    const QString fund = m_logCurrentOnly && !m_originalPath.isEmpty() ? QFileInfo(m_originalPath).fileName()
                                                                        : QString();
    m_window->setLog(m_log.read(500, fund), fund);
}

void DocumentController::openLogFolder()
{
    const QString dir = QFileInfo(m_log.path()).absolutePath();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

} // namespace bh::ui
