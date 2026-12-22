/**
 * @file ImportFormatter.cpp
 * @brief Deterministic, comment-safe sorting of contiguous top-level imports.
 */
#include "Internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cora::fmt::detail {
namespace {

struct ImportEntry {
    std::size_t firstElement = 0;
    std::size_t lastElement = 0;
    ByteOffset start = 0;
    ByteOffset end = 0;
    std::uint32_t firstLine = 0;
    std::uint32_t lastLine = 0;
    std::string key;
};

[[nodiscard]] bool isCommentElement(const Element& element) noexcept {
    return element.kind == Element::Kind::Comment;
}

[[nodiscard]] std::string makeKey(std::string_view source, ByteOffset start,
                                  ByteOffset end) {
    std::string key;
    key.reserve(end - start);
    for (std::size_t i = start; i < end && i < source.size(); ++i) {
        const char ch = source[i];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n' &&
            ch != '\f' && ch != '\v') {
            key.push_back(ch);
        }
    }
    return key;
}

}  // namespace

void sortImports(std::string_view source, const LineMap& /*lines*/,
                 std::vector<Element>& elements, const ast::AST& tree) {
    if (elements.empty() || tree.decls.empty()) {
        return;
    }

    std::vector<ImportEntry> entries;
    for (const ast::DeclInfo& decl : tree.decls) {
        if (decl.node == ast::Node::Null ||
            tree.tag(decl.node) != ast::Node::Tag::ImportDecl) {
            continue;
        }
        if (decl.end_offset <= decl.start_offset) {
            continue;
        }
        ImportEntry entry;
        entry.start = decl.start_offset;
        entry.end = decl.end_offset;
        entry.firstElement = elements.size();
        entry.lastElement = elements.size();
        bool hasComment = false;
        for (std::size_t i = 0; i < elements.size(); ++i) {
            const Element& element = elements[i];
            if (element.end <= entry.start || element.start >= entry.end) {
                continue;
            }
            if (isCommentElement(element)) {
                hasComment = true;
                continue;
            }
            if (entry.firstElement == elements.size()) {
                entry.firstElement = i;
                entry.firstLine = element.startLine;
            }
            entry.lastElement = i;
            entry.lastLine = element.endLine;
        }
        if (hasComment || entry.firstElement == elements.size() ||
            entry.lastElement < entry.firstElement) {
            continue;
        }
        entry.key = makeKey(source, entry.start, entry.end);
        entries.push_back(std::move(entry));
    }
    if (entries.size() < 2) {
        return;
    }
    std::sort(entries.begin(), entries.end(),
              [](const ImportEntry& lhs, const ImportEntry& rhs) {
                  if (lhs.start != rhs.start) {
                      return lhs.start < rhs.start;
                  }
                  return lhs.end < rhs.end;
              });

    std::size_t groupBegin = 0;
    while (groupBegin < entries.size()) {
        std::size_t groupEnd = groupBegin + 1;
        while (groupEnd < entries.size()) {
            const ImportEntry& prev = entries[groupEnd - 1];
            const ImportEntry& next = entries[groupEnd];
            // No comment or unrelated token may lie between the imports.
            if (next.firstElement != prev.lastElement + 1) {
                break;
            }
            // Preserve blank-line-separated import groups.
            if (next.firstLine > prev.lastLine + 1) {
                break;
            }
            groupEnd++;
        }
        if (groupEnd - groupBegin >= 2) {
            const std::size_t firstIdx = entries[groupBegin].firstElement;
            const std::size_t lastIdx =
                entries[groupEnd - 1].lastElement + 1;
            bool contiguous = true;
            for (std::size_t k = groupBegin + 1; k < groupEnd; ++k) {
                if (entries[k].firstElement !=
                    entries[k - 1].lastElement + 1) {
                    contiguous = false;
                    break;
                }
            }
            // Skip sorting when comments are attached to any import in
            // the run or directly precede/follow it without a blank line.
            bool commentAmbiguous = false;
            if (contiguous) {
                for (std::size_t k = groupBegin; k < groupEnd && !commentAmbiguous;
                     ++k) {
                    const ImportEntry& entry = entries[k];
                    if (entry.lastElement + 1 < elements.size()) {
                        const Element& after = elements[entry.lastElement + 1];
                        if (after.kind == Element::Kind::Comment &&
                            after.startLine <= entry.lastLine) {
                            commentAmbiguous = true;
                        }
                    }
                }
                const ImportEntry& firstEntry = entries[groupBegin];
                if (!commentAmbiguous && firstIdx > 0 &&
                    elements[firstIdx - 1].kind == Element::Kind::Comment &&
                    elements[firstIdx - 1].endLine + 1 >=
                        firstEntry.firstLine) {
                    commentAmbiguous = true;
                }
                const ImportEntry& lastEntry = entries[groupEnd - 1];
                if (!commentAmbiguous &&
                    lastEntry.lastElement + 1 < elements.size()) {
                    const Element& after = elements[lastEntry.lastElement + 1];
                    if (after.kind == Element::Kind::Comment &&
                        after.startLine <= lastEntry.lastLine + 1) {
                        commentAmbiguous = true;
                    }
                }
            }
            if (contiguous && !commentAmbiguous && lastIdx <= elements.size()) {
                const int originalBlank =
                    elements[firstIdx].blankLinesBefore;
                const bool originalForce =
                    elements[firstIdx].forceBlankLineBefore;
                std::vector<ImportEntry> sorted(
                    entries.begin() + static_cast<std::ptrdiff_t>(groupBegin),
                    entries.begin() + static_cast<std::ptrdiff_t>(groupEnd));
                std::stable_sort(
                    sorted.begin(), sorted.end(),
                    [](const ImportEntry& lhs, const ImportEntry& rhs) {
                        if (lhs.key != rhs.key) {
                            return lhs.key < rhs.key;
                        }
                        if (lhs.start != rhs.start) {
                            return lhs.start < rhs.start;
                        }
                        return lhs.end < rhs.end;
                    });
                std::vector<Element> replacement;
                replacement.reserve(lastIdx - firstIdx);
                for (std::size_t k = 0; k < sorted.size(); ++k) {
                    const ImportEntry& entry = sorted[k];
                    for (std::size_t e = entry.firstElement;
                         e <= entry.lastElement && e < elements.size(); ++e) {
                        Element copy = elements[e];
                        copy.blankLinesBefore =
                            (e == entry.firstElement && k == 0)
                                ? originalBlank
                                : 0;
                        copy.forceBlankLineBefore =
                            (e == entry.firstElement && k == 0)
                                ? originalForce
                                : false;
                        replacement.push_back(copy);
                    }
                }
                if (replacement.size() == lastIdx - firstIdx) {
                    for (std::size_t k = 0; k < replacement.size(); ++k) {
                        elements[firstIdx + k] = replacement[k];
                    }
                }
            }
        }
        groupBegin = groupEnd;
    }
}

}  // namespace cora::fmt::detail
