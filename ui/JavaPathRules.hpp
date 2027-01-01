/**
 * @file JavaPathRules.hpp
 * @brief 管理页、运行时扫描和持久化使用相同的 Java 路径比较规则。
 */
#pragma once

#include <QString>

namespace JavaPathRules {
#ifdef Q_OS_WIN
inline constexpr auto sensitivity = Qt::CaseInsensitive;
#else
inline constexpr auto sensitivity = Qt::CaseSensitive;
#endif
} // namespace JavaPathRules
