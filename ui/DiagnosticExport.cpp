#include "DiagnosticExport.hpp"

#include "Theme.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

namespace DiagnosticExport {

Choice preview(QWidget *parent, const QString &share, const QString &full) {
    // 游戏进程可能在选择时正常退出，连带销毁父窗口。
    QPointer<QDialog> dialog = new QDialog(parent);
    dialog->setObjectName(QStringLiteral("diagnosticExportPreview"));
    dialog->setWindowTitle(QCoreApplication::translate("DiagnosticExport", "预览导出内容"));
    dialog->resize(620, 420);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);
    auto *details = new QCheckBox(QCoreApplication::translate("DiagnosticExport", "导出完整诊断，仅供本地排障"), dialog);
    details->setObjectName(QStringLiteral("diagnosticFullCheck"));
    Theme::markSwitch(details);
    auto *choice = new QHBoxLayout;
    auto *label = new QLabel(details->text(), dialog);
    label->setWordWrap(true);
    label->setBuddy(details);
    choice->addWidget(label, 1);
    choice->addWidget(details);
    layout->addLayout(choice);
    auto *note = new QLabel(dialog);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto *body = new QPlainTextEdit(dialog);
    body->setObjectName(QStringLiteral("diagnosticPreviewText"));
    body->setReadOnly(true);
    body->setFrameShape(QFrame::NoFrame);
    layout->addWidget(body, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, dialog);
    auto *save = buttons->button(QDialogButtonBox::Save);
    Theme::markButton(save, Theme::ButtonKind::Primary);
    buttons->button(QDialogButtonBox::Cancel)->setText(QCoreApplication::translate("DiagnosticExport", "取消"));
    layout->addWidget(buttons);
    const auto update = [&](bool selected) {
        constexpr qsizetype kPreviewLimit = 128 * 1024;
        if (selected) {
            note->setText(QCoreApplication::translate("DiagnosticExport",
                "完整内容可能包含玩家名、账号标识、地址、路径和日志正文。请勿直接公开。"));
            if (full.size() > kPreviewLimit)
                note->setText(note->text() + QCoreApplication::translate("DiagnosticExport", " 这里只预览末尾部分。"));
            body->setPlainText(full.right(kPreviewLimit));
            save->setText(QCoreApplication::translate("DiagnosticExport", "保存完整内容…"));
        } else {
            note->setText(QCoreApplication::translate("DiagnosticExport",
                "分享副本只包含下方字段。请检查后再分享，保存不会上传文件。"));
            body->setPlainText(share);
            save->setText(QCoreApplication::translate("DiagnosticExport", "保存分享副本…"));
        }
    };
    update(false);
    QObject::connect(details, &QCheckBox::toggled, dialog, update);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    const int result = dialog->exec();
    if (!dialog) return Choice::Cancel;
    const bool selected = details->isChecked();
    delete dialog.data();
    if (result != QDialog::Accepted) return Choice::Cancel;
    return selected ? Choice::Full : Choice::Share;
}

}  // namespace DiagnosticExport
