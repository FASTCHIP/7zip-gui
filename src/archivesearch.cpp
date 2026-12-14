#include "archivesearch.h"
#include <QCheckBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QShortcut>
#include <QStringList>
#include <QStyle>
#include <QShowEvent>
#include <QVBoxLayout>

namespace {
// Display only: the exact byte count stays in the item data.
QString sizeText(qint64 bytes) {
    if (bytes < 0) return QString();
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}
}

ArchiveSearch::ArchiveSearch(QWidget *parent) : QDialog(parent) {
    setObjectName(QStringLiteral("archiveSearch"));
    setWindowTitle(tr("Search in archive"));
    setModal(true);
    setSizeGripEnabled(true);
    resize(660, 430);
    setMinimumWidth(480);

    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(12, 12, 12, 12);
    box->setSpacing(8);

    auto *queryLabel = new QLabel(tr("&Query:"), this);
    queryLabel->setTextFormat(Qt::PlainText);
    query = new QLineEdit(this);
    query->setObjectName(QStringLiteral("searchQuery"));
    query->setMaxLength(256);
    query->setPlaceholderText(tr("Text to find in member names"));
    query->setClearButtonEnabled(true);
    query->setAccessibleName(tr("Query"));
    queryLabel->setBuddy(query);
    run = new QPushButton(tr("&Search"), this);
    run->setObjectName(QStringLiteral("searchRun"));
    run->setAutoDefault(false);
    run->setDefault(false);

    auto *queryRow = new QHBoxLayout;
    queryRow->addWidget(queryLabel);
    queryRow->addWidget(query, 1);
    queryRow->addWidget(run);
    box->addLayout(queryRow);

    content = new QCheckBox(tr("Search file &contents"), this);
    content->setObjectName(QStringLiteral("searchContent"));
    wildcard = new QCheckBox(tr("&Wildcards (* and ?)"), this);
    wildcard->setObjectName(QStringLiteral("searchWildcard"));
    wildcard->setToolTip(tr("Match whole member names: * stands for any run of characters, "
                            "? for exactly one. Neither crosses a directory separator."));
    caseSensitive = new QCheckBox(tr("&Match case"), this);
    caseSensitive->setObjectName(QStringLiteral("searchCase"));
    auto *optionsRow = new QHBoxLayout;
    optionsRow->addWidget(content);
    optionsRow->addWidget(wildcard);
    optionsRow->addWidget(caseSensitive);
    optionsRow->addStretch(1);
    box->addLayout(optionsRow);

    results = new QListWidget(this);
    results->setObjectName(QStringLiteral("searchResults"));
    results->setSelectionMode(QAbstractItemView::SingleSelection);
    results->setEditTriggers(QAbstractItemView::NoEditTriggers);
    results->setUniformItemSizes(true);
    results->setAlternatingRowColors(true);
    results->setTextElideMode(Qt::ElideMiddle);
    results->setWordWrap(false);
    results->setAccessibleName(tr("Search results"));
    results->setAccessibleDescription(tr("Press Enter to locate the item in the archive."));
    results->setMinimumHeight(180);
    box->addWidget(results, 1);

    status = new QLabel(this);
    status->setObjectName(QStringLiteral("searchStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    box->addWidget(status);

    closeButton = new QPushButton(tr("Close"), this);
    closeButton->setObjectName(QStringLiteral("searchClose"));
    closeButton->setAutoDefault(false);
    closeButton->setDefault(false);
    auto *footer = new QHBoxLayout;
    more = new QPushButton(tr("Show more"), this);
    more->setObjectName(QStringLiteral("searchMore"));
    more->setAutoDefault(false);
    more->hide();
    footer->addWidget(more);
    footer->addStretch(1);
    footer->addWidget(closeButton);
    box->addLayout(footer);

    setTabOrder(query, run);
    setTabOrder(run, content);
    setTabOrder(content, wildcard);
    setTabOrder(wildcard, caseSensitive);
    setTabOrder(caseSensitive, results);
    setTabOrder(results, more);
    setTabOrder(more, closeButton);

    connect(run, &QPushButton::clicked, this, [this]{submit();});
    connect(more, &QPushButton::clicked, this, [this]{submit(true);});
    auto reset=[this]{
        if(busy)return;
        clearResults();searched=false;updateStatus();
        query->setPlaceholderText(content->isChecked()?tr("UTF-8 text to find"):
                                  wildcard->isChecked()?tr("Name pattern with * and ?"):
                                  tr("Text to find in member names"));
    };
    connect(query,&QLineEdit::textChanged,this,reset);
    connect(content,&QCheckBox::toggled,this,reset);
    connect(caseSensitive,&QCheckBox::toggled,this,reset);
    // Names and contents are two different matchers; keep them mutually
    // exclusive so a wildcard query never silently becomes literal text.
    connect(wildcard,&QCheckBox::toggled,this,[this,reset](bool on){
        if(on&&content->isChecked())content->setChecked(false);
        syncOptions();
        reset();
    });
    connect(content,&QCheckBox::toggled,this,[this](bool){syncOptions();});
    connect(query, &QLineEdit::returnPressed, this, [this]{submit();});
    connect(closeButton, &QPushButton::clicked, this, [this]{
        if (!busy) { reject(); return; }
        closeButton->setEnabled(false);
        emit stopRequested();
    });
    // Enter on the focused row and double-click both arrive here once.
    connect(results, &QListWidget::itemActivated, this, &ArchiveSearch::activate);
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] {
        query->setFocus(Qt::ShortcutFocusReason);
        query->selectAll();
    });

    updateStatus();
}

void ArchiveSearch::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    query->setFocus(Qt::OtherFocusReason);
    query->selectAll();
}

void ArchiveSearch::submit(bool append) {
    if (busy) return;
    if (query->text().trimmed().isEmpty()) {
        status->setText(tr("Enter a search query."));
        query->setFocus(Qt::OtherFocusReason);
        return;
    }
    if (append && (nextCursor.isEmpty() || content->isChecked())) return;
    if (!append) clearResults();
    appending = append;
    setBusy(true);
    QJsonObject fields;
    if (append) fields.insert(QStringLiteral("cursor"), nextCursor);
    fields.insert(QStringLiteral("query"), query->text());
    fields.insert(QStringLiteral("content"), content->isChecked());
    fields.insert(QStringLiteral("caseSensitive"), caseSensitive->isChecked());
    fields.insert(QStringLiteral("wildcard"), wildcard->isChecked());
    emit requested(fields);
}

void ArchiveSearch::setBusy(bool value) {
    busy = value;
    query->setReadOnly(value);
    syncOptions();
    run->setEnabled(!value);
    more->setEnabled(!value);
    closeButton->setEnabled(true);
    closeButton->setText(value ? tr("Cancel") : tr("Close"));
    if (value) status->setText(tr("Searching..."));
    else updateStatus();
}

void ArchiveSearch::syncOptions() {
    content->setEnabled(!busy && !wildcard->isChecked());
    wildcard->setEnabled(!busy && !content->isChecked());
    caseSensitive->setEnabled(!busy);
}

void ArchiveSearch::clearResults() {
    nextCursor.clear();
    appending = false;
    more->hide();
    results->clear();
    skipped = 0;
    truncated = false;
}

void ArchiveSearch::searchFailed() {
    // A cancelled or stale continuation must not leave the old list activatable.
    clearResults();
    searched = false;
    setBusy(false);
    status->setText(tr("Search stopped. Run the search again."));
}

void ArchiveSearch::setResults(const QJsonObject &result) {
    if (!appending) clearResults();
    const int first = results->count();
    appending = false;
    const QJsonArray matches = result.value(QStringLiteral("matches")).toArray();
    for (const QJsonValue &value : matches) {
        const QJsonObject entry = value.toObject();
        const QString path = entry.value(QStringLiteral("path")).toString();
        if (path.isEmpty()) continue;
        const bool folder = entry.value(QStringLiteral("folder")).toBool();
        const qint64 size = entry.value(QStringLiteral("size")).toVariant().toLongLong();
        auto *row = new QListWidgetItem(path, results);
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        row->setData(Qt::UserRole, path);
        row->setData(Qt::UserRole + 1, folder);
        row->setData(Qt::UserRole + 2, size);
        row->setIcon(style()->standardIcon(folder ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
        row->setToolTip(folder ? tr("Folder") : sizeText(size));
    }
    skipped = result.value(QStringLiteral("skipped")).toInt();
    truncated = result.value(QStringLiteral("truncated")).toBool();
    nextCursor = result.value(QStringLiteral("next")).toString();
    more->setVisible(truncated && !content->isChecked() && !nextCursor.isEmpty());
    searched = true;
    // Results always end the pending request; the parent may still call
    // setBusy(false) afterwards without changing what is shown.
    setBusy(false);
    results->setCurrentRow(results->count() > first ? first : -1);
    if (results->currentItem()) results->scrollToItem(results->currentItem());
    updateStatus();
    if (results->count() > 0 && !query->hasFocus())
        results->setFocus(Qt::OtherFocusReason);
}

void ArchiveSearch::updateStatus() {
    if (busy) {
        status->setText(tr("Searching..."));
        return;
    }
    if (!searched) {
        status->setText(content->isChecked()?tr("UTF-8 files up to 1 MiB. Archive contents up to 64 MiB."):
                        wildcard->isChecked()?tr("Wildcards match whole member names only."):
                        tr("Press Enter to locate the item in the archive."));
        return;
    }
    QStringList parts;
    parts << (results->count() > 0 ? tr("Matches: %1").arg(results->count()) : tr("No matches."));
    if (skipped > 0) parts << tr("Skipped: %1").arg(skipped);
    if (truncated && nextCursor.isEmpty()) parts << tr("Results truncated.");
    if (skipped && content->isChecked()) parts << tr("Some entries were too large, linked, binary or not UTF-8.");
    status->setText(parts.join(QStringLiteral("  ·  ")));
}

void ArchiveSearch::activate(QListWidgetItem *item) {
    if (!item || busy) return;
    const QString path = item->data(Qt::UserRole).toString();
    if (path.isEmpty()) return;
    emit chosen(path, item->data(Qt::UserRole + 1).toBool());
    accept();
}