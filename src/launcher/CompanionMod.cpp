/**
 * @file CompanionMod.cpp
 * @brief 游戏内提问的模组 jar：挑资源、释放到 Maven 目录、拼启动参数（见 .hpp）。
 */

#include "CompanionMod.hpp"

#include "util/AppPaths.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {

/// 主类在参数表里的下标：`-cp <classpath>`（或 `-classpath`）后面那一个。JVM 参数要排在主类
/// 之前才被 JVM 当成选项。找不到 `-cp` 就退回第一个不带 `-` 的参数，再没有就放末尾。
int mainClassIndex(const QStringList &arguments) {
    for (int i = 0; i + 2 < arguments.size(); ++i) {
        if (arguments.at(i) == QLatin1String("-cp") ||
            arguments.at(i) == QLatin1String("-classpath")) {
            return i + 2;
        }
    }
    for (int i = 0; i < arguments.size(); ++i) {
        if (!arguments.at(i).startsWith(QLatin1Char('-'))) return i;
    }
    return int(arguments.size());
}

/// 给 `-Dname=值` 这一类参数接上 @p value：参数表里已有同名参数就并进最后那一条（同名参数
/// 只有最后一条生效），用 `;` 分隔；一条都没有就插在主类之前。
void appendJvmProperty(QStringList *arguments, const QString &prefix, const QString &value) {
    for (int i = arguments->size() - 1; i >= 0; --i) {
        if (!arguments->at(i).startsWith(prefix)) continue;
        QString &current = (*arguments)[i];
        if (current.size() > prefix.size()) current += QLatin1Char(';');
        current += value;
        return;
    }
    arguments->insert(mainClassIndex(*arguments), prefix + value);
}

/// 给 `--flag 值` 这一类参数接上 @p value：已有同名参数就并进最后那一条，用 `,` 分隔；
/// 一条都没有就追加在参数表末尾（游戏参数的位置）。
void appendValueFlag(QStringList *arguments, const QString &flag, const QString &value) {
    for (int i = arguments->size() - 2; i >= 0; --i) {
        if (arguments->at(i) != flag) continue;
        QString &current = (*arguments)[i + 1];
        if (!current.isEmpty()) current += QLatin1Char(',');
        current += value;
        return;
    }
    arguments->append(flag);
    arguments->append(value);
}

}  // namespace

QString CompanionMod::jarLoader(const QString &loaderKey) {
    const QString key = loaderKey.trimmed().toLower();
    if (key == QLatin1String("fabric") || key == QLatin1String("fabric-loader")) {
        return QStringLiteral("fabric");
    }
    // Quilt 用 Fabric 的 jar（`fabric.addMods` 在 Quilt 上无效，参数名在下面分开）。
    if (key == QLatin1String("quilt") || key == QLatin1String("quilt-loader")) {
        return QStringLiteral("fabric");
    }
    if (key == QLatin1String("forge")) return QStringLiteral("forge");
    if (key == QLatin1String("neoforge")) return QStringLiteral("neoforge");
    return {};
}

QString CompanionMod::jarFileName(const QString &loaderKey, const QString &minecraftVersion) {
    const QString loader = jarLoader(loaderKey);
    const QString version = minecraftVersion.trimmed();
    if (loader.isEmpty() || version.isEmpty()) return {};
    return QStringLiteral("wtfml-companion-%1-%2.jar").arg(loader, version);
}

QString CompanionMod::chooseJar(const QString &loaderKey, const QString &minecraftVersion,
                                bool gameAskEnabled, const QString &configurationProblem) {
    if (!gameAskEnabled || !configurationProblem.isEmpty()) return {};
    const QString fileName = jarFileName(loaderKey, minecraftVersion);
    if (fileName.isEmpty()) return {};
    const QString resource = QStringLiteral(":/companion-mod/") + fileName;
    return QFile::exists(resource) ? resource : QString();
}

QString CompanionMod::mavenRoot() {
    return AppPaths::localDataRoot() + QStringLiteral("/companion-mod");
}

QString CompanionMod::releaseJar(const QString &sourcePath, QString *problem) {
    const auto fail = [problem](const QString &message) {
        if (problem != nullptr) *problem = message;
        return QString();
    };
    if (sourcePath.isEmpty()) {
        return fail(QCoreApplication::translate("CompanionMod", "没有要释放的模组 jar。"));
    }
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(QCoreApplication::translate("CompanionMod", "无法读取模组 jar：%1")
                        .arg(source.errorString()));
    }
    const QByteArray bytes = source.readAll();
    source.close();
    if (bytes.isEmpty()) {
        return fail(QCoreApplication::translate("CompanionMod", "模组 jar 是空的。"));
    }
    QString artifact = QFileInfo(sourcePath).fileName();
    if (!artifact.endsWith(QLatin1String(".jar"), Qt::CaseInsensitive)) {
        return fail(QCoreApplication::translate("CompanionMod", "模组文件名不是 .jar：%1").arg(artifact));
    }
    artifact.chop(4);
    const QString hash = QString::fromLatin1(
                             QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())
                             .left(8);
    const QString directory = mavenRoot() + QStringLiteral("/wtfml/") + artifact +
                              QLatin1Char('/') + hash;
    const QString targetPath = directory + QLatin1Char('/') + artifact + QLatin1Char('-') + hash +
                               QStringLiteral(".jar");
    // 已存在且大小一致就当是同一份，不重写（每次都整份重写没有意义，加载器还可能正读着它）。
    if (QFileInfo(targetPath).exists() && QFileInfo(targetPath).size() == bytes.size()) {
        return QDir::toNativeSeparators(targetPath);
    }
    if (!QDir().mkpath(directory)) {
        return fail(QCoreApplication::translate("CompanionMod", "无法创建模组目录：%1")
                        .arg(QDir::toNativeSeparators(directory)));
    }
    // 先写临时文件再改名：写一半失败不会留半份 jar 给加载器。
    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QCoreApplication::translate("CompanionMod", "无法写入模组 jar：%1")
                        .arg(file.errorString()));
    }
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        return fail(QCoreApplication::translate("CompanionMod", "写入模组 jar 失败：%1")
                        .arg(file.errorString()));
    }
    return QDir::toNativeSeparators(targetPath);
}

QStringList CompanionMod::applyArguments(const QStringList &arguments, const QString &loaderKey,
                                         const QString &jarPath) {
    if (jarPath.isEmpty()) return arguments;
    const QString key = loaderKey.trimmed().toLower();
    const QString path = QDir::toNativeSeparators(jarPath);
    QStringList out = arguments;
    if (key == QLatin1String("fabric") || key == QLatin1String("fabric-loader")) {
        appendJvmProperty(&out, QStringLiteral("-Dfabric.addMods="), path);
        return out;
    }
    if (key == QLatin1String("quilt") || key == QLatin1String("quilt-loader")) {
        appendJvmProperty(&out, QStringLiteral("-Dloader.addMods="), path);
        return out;
    }
    if (key != QLatin1String("forge") && key != QLatin1String("neoforge")) return arguments;
    // Forge 1.20.1 / NeoForge 1.21.1：`--fml.mavenRoots <根> --fml.mods wtfml:<名>:<哈希>`，后者
    // 里的版本号就是 Maven 目录里那一层（= 内容哈希前 8 位）。
    const QFileInfo jarInfo(path);
    const QString versionDir = jarInfo.absolutePath();            // <根>/wtfml/<名>/<版本>
    const QString version = QFileInfo(versionDir).fileName();
    const QString artifactDir = QFileInfo(versionDir).absolutePath();  // <根>/wtfml/<名>
    const QString artifact = QFileInfo(artifactDir).fileName();
    const QString root = QFileInfo(QFileInfo(artifactDir).absolutePath()).absolutePath();  // <根>
    appendValueFlag(&out, QStringLiteral("--fml.mavenRoots"), QDir::toNativeSeparators(root));
    appendValueFlag(&out, QStringLiteral("--fml.mods"),
                    QStringLiteral("wtfml:%1:%2").arg(artifact, version));
    return out;
}
