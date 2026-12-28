#pragma once

#include <QFileInfo>
#include <QString>
#include <QStringList>

namespace opentm::tm_ui {

// names of the .elf files a program may have been made from, likeliest first
inline QStringList elf_names_for(const QString& program) {
    const auto base = QFileInfo(program).completeBaseName();
    QStringList names{base + QStringLiteral(".elf")};
    // PSL1GHT makes NAME.fake.self from NAME.elf
    const auto fake = QStringLiteral(".fake");
    if (base.size() > fake.size() && base.endsWith(fake, Qt::CaseInsensitive)) names << base.chopped(fake.size()) + QStringLiteral(".elf");
    return names;
}

} // namespace opentm::tm_ui
