/**
 * @file SuppressionHandler.cpp
 * @brief Implements source-range based formatter suppression directives.
 */
#include "Internal.h"

#include <Cora/AST/AST.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cora::fmt::detail {
namespace {

struct NodeSpan {
    ByteOffset start = 0;
    ByteOffset end = 0;
};

[[nodiscard]] bool isEligibleTag(ast::Node::Tag tag) noexcept {
    switch (tag) {
        case ast::Node::Tag::Root:
        case ast::Node::Tag::Malformed:
        case ast::Node::Tag::GenericParams:
        case ast::Node::Tag::GenericArgs:
            return false;
        default:
            return true;
    }
}

[[nodiscard]] std::vector<NodeSpan> collectEligibleSpans(
    const ast::AST& tree) {
    std::vector<NodeSpan> spans;
    spans.reserve(tree.nodeCount());
    for (ast::NodeIndex index = 0;
         index < static_cast<ast::NodeIndex>(tree.nodeCount()); ++index) {
        if (!isEligibleTag(tree.tag(index))) {
            continue;
        }
        const ast::Node::TIndex first = tree.firstToken(index);
        const ast::Node::TIndex last = tree.lastToken(index);
        if (first == ast::Node::TNull || last == ast::Node::TNull) {
            continue;
        }
        const ByteOffset start = tree.tokenStart(first);
        const ByteOffset end = tree.tokenEnd(last);
        if (end <= start) {
            continue;
        }
        spans.push_back(NodeSpan{start, end});
    }
    std::sort(spans.begin(), spans.end(),
              [](const NodeSpan& lhs, const NodeSpan& rhs) {
                  if (lhs.start != rhs.start) {
                      return lhs.start < rhs.start;
                  }
                  return lhs.end > rhs.end;
              });
    // Keep only outermost spans for identical starts.
    std::vector<NodeSpan> unique;
    unique.reserve(spans.size());
    for (const NodeSpan& span : spans) {
        if (!unique.empty() && unique.back().start == span.start) {
            continue;
        }
        unique.push_back(span);
    }
    return unique;
}

[[nodiscard]] ByteOffset extendLineStart(std::string_view source,
                                         const LineMap& lines,
                                         ByteOffset offset) {
    const std::uint32_t line = lines.lineOf(offset);
    const std::size_t begin = lines.lineStart(line);
    for (std::size_t i = begin; i < offset; ++i) {
        const char ch = source[i];
        if (ch != ' ' && ch != '\t' && ch != '\f' && ch != '\v') {
            return offset;
        }
    }
    return static_cast<ByteOffset>(begin);
}

[[nodiscard]] ByteOffset extendLineEnd(std::string_view source,
                                       const LineMap& lines,
                                       ByteOffset offset) {
    const std::uint32_t line = lines.lineOf(offset > 0 ? offset - 1 : 0);
    const std::size_t contentEnd = lines.lineContentEnd(line);
    for (std::size_t i = offset; i < contentEnd; ++i) {
        const char ch = source[i];
        if (ch != ' ' && ch != '\t' && ch != '\f' && ch != '\v') {
            return offset;
        }
    }
    const std::size_t end = lines.lineEnd(line);
    return static_cast<ByteOffset>(std::min(end, source.size()));
}

FormatDiagnostic makeWarning(ByteOffset start, ByteOffset end,
                             std::string message) {
    FormatDiagnostic diagnostic;
    diagnostic.severity = diag::Severity::Warning;
    diagnostic.startOffset = start;
    diagnostic.endOffset = end;
    diagnostic.message = std::move(message);
    return diagnostic;
}

struct SpanSelection {
    ByteOffset end = 0;
};

}  // namespace

SuppressionResult analyzeSuppressions(std::string_view source,
                                      const LineMap& lines,
                                      std::vector<Element>& elements,
                                      const ast::AST& tree,
                                      std::size_t /*leadingTokenIndex*/) {
    SuppressionResult result;

    std::size_t firstToken = elements.size();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (elements[i].kind == Element::Kind::Token) {
            firstToken = i;
            break;
        }
    }
    for (std::size_t i = 0; i < firstToken && i < elements.size(); ++i) {
        if (elements[i].directive == DirectiveKind::IgnoreFile) {
            result.ignoreFile = true;
            return result;
        }
    }

    const std::vector<NodeSpan> nodes = collectEligibleSpans(tree);
    std::vector<ByteRange> ranges;
    int offDepth = 0;
    ByteOffset offStart = 0;
    ByteOffset offDirectiveStart = 0;
    ByteOffset claimedEnd = 0;
    bool hasClaimed = false;

    for (std::size_t i = 0; i < elements.size(); ++i) {
        Element& element = elements[i];
        if (element.kind != Element::Kind::Comment) {
            continue;
        }
        switch (element.directive) {
            case DirectiveKind::IgnoreFile:
                // Only the top-of-file location is meaningful.
                break;
            case DirectiveKind::Off: {
                if (offDepth == 0) {
                    offDirectiveStart = element.start;
                    offStart = element.lineStartOnly
                                   ? static_cast<ByteOffset>(
                                         lines.lineStart(element.startLine))
                                   : element.start;
                }
                ++offDepth;
                break;
            }
            case DirectiveKind::On: {
                if (offDepth == 0) {
                    result.warnings.push_back(makeWarning(
                        element.start, element.end,
                        "unmatched 'cora-fmt: on' directive"));
                    break;
                }
                --offDepth;
                if (offDepth == 0) {
                    const ByteOffset end =
                        extendLineEnd(source, lines, element.end);
                    ranges.push_back(ByteRange{offStart, end});
                    offStart = 0;
                    offDirectiveStart = 0;
                }
                break;
            }
            case DirectiveKind::Skip: {
                if (offDepth > 0) {
                    break;
                }
                const ByteOffset searchFrom =
                    hasClaimed && claimedEnd > element.end ? claimedEnd
                                                           : element.end;
                const auto it = std::lower_bound(
                    nodes.begin(), nodes.end(), searchFrom,
                    [](const NodeSpan& span, ByteOffset offset) {
                        return span.start < offset;
                    });
                if (it == nodes.end()) {
                    result.warnings.push_back(makeWarning(
                        element.start, element.end,
                        "no eligible syntax node follows 'cora-fmt: skip'; "
                        "directive ignored"));
                    break;
                }
                ByteOffset start = it->start;
                if (element.lineStartOnly &&
                    lines.lineOf(start) > element.endLine) {
                    start = extendLineStart(source, lines, start);
                } else if (lines.lineOf(start) == element.endLine) {
                    // Node begins later on the same source line as the
                    // directive; preserve only the node itself.
                } else {
                    start = extendLineStart(source, lines, start);
                }
                ranges.push_back(ByteRange{start, it->end});
                claimedEnd = it->end;
                hasClaimed = true;
                break;
            }
            case DirectiveKind::None:
                break;
        }
    }

    if (offDepth > 0) {
        result.warnings.push_back(makeWarning(
            offDirectiveStart, offDirectiveStart + 1,
            "unmatched 'cora-fmt: off' directive; preserving remaining source"));
        ranges.push_back(ByteRange{offStart,
                                   static_cast<ByteOffset>(source.size())});
    }

    std::sort(ranges.begin(), ranges.end(),
              [](const ByteRange& lhs, const ByteRange& rhs) {
                  if (lhs.start != rhs.start) {
                      return lhs.start < rhs.start;
                  }
                  return lhs.end < rhs.end;
              });
    for (const ByteRange& range : ranges) {
        if (range.end <= range.start) {
            continue;
        }
        if (!result.ranges.empty() &&
            range.start <= result.ranges.back().end) {
            result.ranges.back().end =
                std::max(result.ranges.back().end, range.end);
        } else {
            result.ranges.push_back(range);
        }
    }
    return result;
}

}  // namespace cora::fmt::detail
