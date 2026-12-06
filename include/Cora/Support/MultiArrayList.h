#ifndef CORA_SUPPORT_MULTIARRAYLIST_H
#define CORA_SUPPORT_MULTIARRAYLIST_H

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace cora
{

    template <typename Struct>
    struct StructTraits;

    template <typename Struct, typename Allocator = std::allocator<Struct>>
    class MultiArrayList
    {
        using Traits = StructTraits<Struct>;
        using TiedFields = decltype(Traits::tie(std::declval<Struct &>()));

        template <std::size_t Index>
        using FieldType = std::remove_reference_t<
            std::tuple_element_t<Index, TiedFields>>;

        template <std::size_t Index>
        using FieldAllocator = typename std::allocator_traits<
            Allocator>::template rebind_alloc<FieldType<Index>>;

        template <std::size_t Index>
        using Column = std::vector<FieldType<Index>, FieldAllocator<Index>>;

        template <std::size_t... Indices>
        static auto makeColumns(const Allocator &allocator,
                                std::index_sequence<Indices...>)
            -> std::tuple<Column<Indices>...>
        {
            return std::tuple<Column<Indices>...>{
                Column<Indices>{FieldAllocator<Indices>{allocator}}...};
        }

        using Columns =
            decltype(makeColumns(std::declval<const Allocator &>(),
                                 std::make_index_sequence<
                                     std::tuple_size<TiedFields>::value>{}));

        static_assert(std::tuple_size<TiedFields>::value != 0,
                      "MultiArrayList requires at least one field");

    public:
        using ValueType = Struct;
        using AllocatorType = Allocator;
        using Field = typename Traits::Field;

        struct Slice
        {
            const MultiArrayList *list = nullptr;

            template <Field Column>
            auto items() const noexcept
            {
                return list->template items<Column>();
            }

            template <Field Column>
            decltype(auto) item(std::size_t index) const noexcept
            {
                return list->template item<Column>(index);
            }

            [[nodiscard]] std::size_t size() const noexcept
            {
                return list == nullptr ? 0 : list->size();
            }

            [[nodiscard]] bool empty() const noexcept { return size() == 0; }

            [[nodiscard]] Struct get(std::size_t index) const
            {
                return (*list)[index];
            }
        };

        MultiArrayList() : columns_(makeColumns(
                               allocator_,
                               std::make_index_sequence<
                                   std::tuple_size<TiedFields>::value>{}))
        {
        }

        explicit MultiArrayList(Allocator allocator)
            : allocator_(std::move(allocator)),
              columns_(makeColumns(
                  allocator_, std::make_index_sequence<
                                  std::tuple_size<TiedFields>::value>{}))
        {
        }

        MultiArrayList(const MultiArrayList &) = default;
        MultiArrayList &operator=(const MultiArrayList &) = default;
        MultiArrayList(MultiArrayList &&) noexcept = default;
        MultiArrayList &operator=(MultiArrayList &&) noexcept = default;

        [[nodiscard]] std::size_t size() const noexcept
        {
            return std::get<0>(columns_).size();
        }

        [[nodiscard]] std::size_t capacity() const noexcept
        {
            return minimumCapacity(
                std::make_index_sequence<
                    std::tuple_size<Columns>::value>{});
        }

        [[nodiscard]] bool empty() const noexcept { return size() == 0; }

        void reserve(std::size_t capacity)
        {
            reserveColumns(capacity,
                           std::make_index_sequence<
                               std::tuple_size<Columns>::value>{});
        }

        void ensure_total_capacity(std::size_t capacity) { reserve(capacity); }
        void ensureTotalCapacity(std::size_t capacity) { reserve(capacity); }
        void ensure_unused_capacity(std::size_t additional)
        {
            const std::size_t current_size = size();
            if (additional > static_cast<std::size_t>(-1) - current_size)
                throw std::length_error("MultiArrayList capacity overflow");
            reserve(current_size + additional);
        }
        void ensureUnusedCapacity(std::size_t additional)
        {
            ensure_unused_capacity(additional);
        }

        void clear() noexcept
        {
            clearColumns(std::make_index_sequence<
                         std::tuple_size<Columns>::value>{});
        }

        void clear_retaining_capacity() noexcept { clear(); }
        void clearRetainingCapacity() noexcept { clear(); }
        void deinit()
        {
            clear();
            shrinkColumns(std::make_index_sequence<
                          std::tuple_size<Columns>::value>{});
        }

        std::size_t add(Struct value)
        {
            const std::size_t index = size();
            appendColumns(std::move(value),
                          std::make_index_sequence<
                              std::tuple_size<Columns>::value>{});
            return index;
        }

        void append(Struct value) { (void)add(std::move(value)); }
        void append_assume_capacity(Struct value)
        {
            assert(size() < capacity());
            append(std::move(value));
        }
        void appendAssumeCapacity(Struct value)
        {
            append_assume_capacity(std::move(value));
        }

        void set(std::size_t index, Struct value)
        {
            setColumns(index, std::move(value),
                       std::make_index_sequence<
                           std::tuple_size<Columns>::value>{});
        }

        [[nodiscard]] Struct operator[](std::size_t index) const
        {
            return makeValue(index,
                             std::make_index_sequence<
                                 std::tuple_size<Columns>::value>{});
        }

        [[nodiscard]] Struct pop()
        {
            assert(!empty());
            const Struct value = (*this)[size() - 1];
            popColumns(std::make_index_sequence<
                       std::tuple_size<Columns>::value>{});
            return value;
        }

        void swap_remove(std::size_t index)
        {
            assert(index < size());
            const std::size_t last = size() - 1;
            if (index != last)
            {
                swapRemoveColumns(
                    index, last,
                    std::make_index_sequence<
                        std::tuple_size<Columns>::value>{});
            }
            popColumns(std::make_index_sequence<
                       std::tuple_size<Columns>::value>{});
        }
        void swapRemove(std::size_t index) { swap_remove(index); }

        void ordered_remove(std::size_t index)
        {
            assert(index < size());
            orderedRemoveColumns(index, std::make_index_sequence<
                                            std::tuple_size<Columns>::value>{});
        }
        void orderedRemove(std::size_t index) { ordered_remove(index); }

        void shrink_and_free(std::size_t new_size)
        {
            assert(new_size <= size());
            if (new_size < size())
            {
                resizeColumns(new_size, std::make_index_sequence<
                                            std::tuple_size<Columns>::value>{});
            }
            shrinkColumns(std::make_index_sequence<
                          std::tuple_size<Columns>::value>{});
        }
        void shrinkAndFree(std::size_t new_size) { shrink_and_free(new_size); }

        [[nodiscard]] auto get(std::size_t index) noexcept
        {
            return getColumns(index,
                              std::make_index_sequence<
                                  std::tuple_size<Columns>::value>{});
        }

        [[nodiscard]] auto get(std::size_t index) const noexcept
        {
            return getColumns(index,
                              std::make_index_sequence<
                                  std::tuple_size<Columns>::value>{});
        }

        template <Field Column>
        auto &items() noexcept
        {
            return std::get<static_cast<std::size_t>(Column)>(columns_);
        }

        template <Field Column>
        const auto &items() const noexcept
        {
            return std::get<static_cast<std::size_t>(Column)>(columns_);
        }

        template <Field Column>
        decltype(auto) item(std::size_t index) noexcept
        {
            return items<Column>()[index];
        }

        template <Field Column>
        decltype(auto) item(std::size_t index) const noexcept
        {
            return items<Column>()[index];
        }

        [[nodiscard]] Slice slice() const noexcept { return Slice{this}; }

    private:
        template <std::size_t... Indices>
        void reserveColumns(std::size_t capacity,
                            std::index_sequence<Indices...>)
        {
            (std::get<Indices>(columns_).reserve(capacity), ...);
        }

        template <std::size_t... Indices>
        void clearColumns(std::index_sequence<Indices...>) noexcept
        {
            (std::get<Indices>(columns_).clear(), ...);
        }

        template <std::size_t... Indices>
        void popColumns(std::index_sequence<Indices...>)
        {
            (std::get<Indices>(columns_).pop_back(), ...);
        }

        template <std::size_t... Indices>
        void resizeColumns(std::size_t length,
                           std::index_sequence<Indices...>)
        {
            (std::get<Indices>(columns_).resize(length), ...);
        }

        template <std::size_t... Indices>
        void shrinkColumns(std::index_sequence<Indices...>)
        {
            (std::get<Indices>(columns_).shrink_to_fit(), ...);
        }

        template <std::size_t... Indices>
        void orderedRemoveColumns(std::size_t index,
                                  std::index_sequence<Indices...>)
        {
            ([&]
             {
                 auto &column = std::get<Indices>(columns_);
                 column.erase(column.begin() +
                              static_cast<typename std::remove_reference_t<
                                  decltype(column)>::difference_type>(index)); }(),
             ...);
        }

        template <std::size_t... Indices>
        void swapRemoveColumns(std::size_t index, std::size_t last,
                               std::index_sequence<Indices...>)
        {
            ((std::get<Indices>(columns_)[index] =
                  std::move(std::get<Indices>(columns_)[last])),
             ...);
        }

        template <std::size_t... Indices>
        void appendColumns(Struct &&value, std::index_sequence<Indices...>)
        {
            auto fields = Traits::tie(value);
            const std::size_t previous_size = size();
            try
            {
                (std::get<Indices>(columns_).push_back(
                     std::move(std::get<Indices>(fields))),
                 ...);
            }
            catch (...)
            {
                rollbackAppend(previous_size,
                               std::make_index_sequence<
                                   std::tuple_size<Columns>::value>{});
                throw;
            }
        }

        template <std::size_t... Indices>
        void setColumns(std::size_t index, Struct &&value,
                        std::index_sequence<Indices...>)
        {
            auto fields = Traits::tie(value);
            ((std::get<Indices>(columns_)[index] =
                  std::move(std::get<Indices>(fields))),
             ...);
        }

        template <std::size_t... Indices>
        Struct makeValue(std::size_t index,
                         std::index_sequence<Indices...>) const
        {
            return Struct{std::get<Indices>(columns_)[index]...};
        }

        template <std::size_t... Indices>
        auto getColumns(std::size_t index,
                        std::index_sequence<Indices...>) noexcept
        {
            return std::tuple<decltype(std::get<Indices>(columns_)[index])...>(
                std::get<Indices>(columns_)[index]...);
        }

        template <std::size_t... Indices>
        auto getColumns(std::size_t index,
                        std::index_sequence<Indices...>) const noexcept
        {
            return std::tuple<decltype(std::get<Indices>(columns_)[index])...>(
                std::get<Indices>(columns_)[index]...);
        }

        template <std::size_t... Indices>
        [[nodiscard]] std::size_t minimumCapacity(
            std::index_sequence<Indices...>) const noexcept
        {
            std::size_t result = static_cast<std::size_t>(-1);
            ((result = std::min(result,
                                std::get<Indices>(columns_).capacity())),
             ...);
            return result;
        }

        template <std::size_t... Indices>
        void rollbackAppend(std::size_t previous_size,
                            std::index_sequence<Indices...>) noexcept
        {
            ([&]
             {
                 auto &column = std::get<Indices>(columns_);
                 if (column.size() > previous_size)
                     column.pop_back(); }(),
             ...);
        }

        Allocator allocator_{};
        Columns columns_;
    };

} // namespace cora

#define CORA_REGISTER_MULTI_ARRAY_STRUCT_2(StructName, A, B) \
    namespace cora                                           \
    {                                                        \
        template <>                                          \
        struct StructTraits<StructName>                      \
        {                                                    \
            enum class Field : std::size_t                   \
            {                                                \
                A,                                           \
                B,                                           \
                _Count                                       \
            };                                               \
            static constexpr std::size_t field_count = 2;    \
            template <typename S>                            \
            static auto tie(S &value) noexcept               \
            {                                                \
                return std::tie(value.A, value.B);           \
            }                                                \
        };                                                   \
    }

#define CORA_REGISTER_MULTI_ARRAY_STRUCT_3(StructName, A, B, C) \
    namespace cora                                              \
    {                                                           \
        template <>                                             \
        struct StructTraits<StructName>                         \
        {                                                       \
            enum class Field : std::size_t                      \
            {                                                   \
                A,                                              \
                B,                                              \
                C,                                              \
                _Count                                          \
            };                                                  \
            static constexpr std::size_t field_count = 3;       \
            template <typename S>                               \
            static auto tie(S &value) noexcept                  \
            {                                                   \
                return std::tie(value.A, value.B, value.C);     \
            }                                                   \
        };                                                      \
    }

#define CORA_REGISTER_MULTI_ARRAY_STRUCT_4(StructName, A, B, C, D)   \
    namespace cora                                                   \
    {                                                                \
        template <>                                                  \
        struct StructTraits<StructName>                              \
        {                                                            \
            enum class Field : std::size_t                           \
            {                                                        \
                A,                                                   \
                B,                                                   \
                C,                                                   \
                D,                                                   \
                _Count                                               \
            };                                                       \
            static constexpr std::size_t field_count = 4;            \
            template <typename S>                                    \
            static auto tie(S &value) noexcept                       \
            {                                                        \
                return std::tie(value.A, value.B, value.C, value.D); \
            }                                                        \
        };                                                           \
    }

#define CORA_SELECT_MULTI_ARRAY_STRUCT(_1, _2, _3, _4, _5, NAME, ...) NAME
#define REGISTER_MULTI_ARRAY_STRUCT(...)                                        \
    CORA_SELECT_MULTI_ARRAY_STRUCT(                                             \
        __VA_ARGS__, CORA_REGISTER_MULTI_ARRAY_STRUCT_4,                        \
        CORA_REGISTER_MULTI_ARRAY_STRUCT_3, CORA_REGISTER_MULTI_ARRAY_STRUCT_2, \
        cora_unused)                                                            \
    (__VA_ARGS__)

#endif // CORA_SUPPORT_MULTIARRAYLIST_H
