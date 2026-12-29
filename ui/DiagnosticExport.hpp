#pragma once

#include <QString>

class QWidget;

namespace DiagnosticExport {

enum class Choice { Cancel, Share, Full };

/// 调用者在打开对话框之前固定两份内容，保存时使用同一份快照。
Choice preview(QWidget *parent, const QString &share, const QString &full);

}  // namespace DiagnosticExport
