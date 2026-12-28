#include "source_lookup.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace opentm::tm_core {

std::string normal_path(std::string_view path) {
    if (path.find("/.") == std::string_view::npos && path.find("//") == std::string_view::npos && !path.starts_with("./")) return std::string(path);

    const bool rooted = path.starts_with('/');
    std::vector<std::string_view> parts;
    for (std::size_t at = 0; at <= path.size();) {
        const auto end  = std::min(path.find('/', at), path.size());
        const auto part = path.substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == ".." && !parts.empty() && parts.back() != "..") {
            parts.pop_back();
        } else if (part != ".." || !rooted) {
            parts.push_back(part);
        }
    }
    std::string out;
    for (const auto part : parts) {
        if (rooted || !out.empty()) out += '/';
        out += part;
    }
    return out;
}

std::optional<std::string> plain_name(std::string_view s) {
    if (!s.starts_with("_Z")) return std::nullopt;
    s.remove_prefix(2);
    const bool nested = s.starts_with('N');
    if (nested) s.remove_prefix(1);
    while (nested && !s.empty() && (s.front() == 'K' || s.front() == 'V' || s.front() == 'r')) s.remove_prefix(1);
    if (s.starts_with('L')) s.remove_prefix(1);

    std::string out;
    while (!s.empty() && s.front() >= '1' && s.front() <= '9') {
        std::size_t length = 0;
        while (!s.empty() && s.front() >= '0' && s.front() <= '9' && length < 10000) {
            length = length * 10 + static_cast<std::size_t>(s.front() - '0');
            s.remove_prefix(1);
        }
        if (length > s.size()) return std::nullopt;
        const auto part = s.substr(0, length);
        s.remove_prefix(length);
        if (!out.empty()) out += "::";
        out += part.starts_with("_GLOBAL__N") ? std::string_view("(anonymous)") : part;
        if (!nested) return out;
    }
    if (out.empty() || !s.starts_with('E')) return std::nullopt;
    return out;
}

std::vector<const elf_symbol*> functions_named(const symbol_table& symbols, std::string_view name) {
    std::vector<const elf_symbol*> exact, plain, last;
    if (name.empty()) return exact;
    const auto add = [](std::vector<const elf_symbol*>& to, const elf_symbol& f) {
        for (const auto* have : to) {
            if (have->address == f.address) return;
        }
        to.push_back(&f);
    };
    for (const auto& f : symbols.functions()) {
        // assembly code labels the code itself .name
        if (f.name == name || (f.name.starts_with('.') && std::string_view(f.name).substr(1) == name)) {
            add(exact, f);
            continue;
        }
        const auto readable = plain_name(f.name);
        if (!readable) continue;
        if (*readable == name) {
            add(plain, f);
        } else if (readable->size() > name.size() + 2 && readable->ends_with(name) && readable->compare(readable->size() - name.size() - 2, 2, "::") == 0) {
            add(last, f);
        }
    }
    return !exact.empty() ? exact : !plain.empty() ? plain : last;
}

void source_index::build(const line_table& lines, const symbol_table& symbols) {
    files_.clear();

    // a line comes back many times in a function, and the first address is where it starts
    std::map<std::string, std::map<std::pair<std::uint32_t, std::uint64_t>, std::uint64_t>> found;
    for (const auto& row : lines.rows()) {
        if (row.end_of_sequence || !row.is_stmt || row.file.empty()) continue;
        const auto* f = symbols.find(row.address);
        found[row.file].try_emplace({row.line, f ? f->address : 0}, row.address);
    }
    for (auto& [name, starts] : found) {
        source_file file{name, {}};
        for (const auto& [key, address] : starts) file.lines.push_back({key.first, key.second, address});
        files_.push_back(std::move(file));
    }
}

const source_index::source_file* source_index::file(const std::string& name) const {
    const auto it = std::lower_bound(files_.begin(), files_.end(), name, [](const source_file& f, const std::string& n) { return f.name < n; });
    return it != files_.end() && it->name == name ? &*it : nullptr;
}

std::vector<std::string> source_index::files() const {
    std::vector<std::string> out;
    for (const auto& f : files_) out.push_back(f.name);
    return out;
}

std::vector<std::uint32_t> source_index::lines_with_code(const std::string& name) const {
    std::vector<std::uint32_t> out;
    if (const auto* f = file(name)) {
        for (const auto& l : f->lines) {
            if (out.empty() || out.back() != l.line) out.push_back(l.line);
        }
    }
    return out;
}

std::optional<source_index::place> source_index::place_for(const std::string& name, std::uint32_t line) const {
    const auto* f = file(name);
    if (!f) return std::nullopt;
    auto it = std::lower_bound(f->lines.begin(), f->lines.end(), line, [](const code_line& l, std::uint32_t n) { return l.line < n; });
    if (it == f->lines.end()) return std::nullopt;
    place out{it->line, {}};
    for (; it != f->lines.end() && it->line == out.line; ++it) out.addresses.push_back(it->address);
    std::sort(out.addresses.begin(), out.addresses.end());
    return out;
}

} // namespace opentm::tm_core
