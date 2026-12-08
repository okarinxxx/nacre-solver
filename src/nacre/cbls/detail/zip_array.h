#ifndef NACRE_CBLS_DETAIL_ZIP_ARRAY_H
#define NACRE_CBLS_DETAIL_ZIP_ARRAY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/constant_pool.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/indexed_expr_binding.h"
#include "nacre/cbls/detail/node_work_types.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/trigger_list.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_vector.h"

namespace nacre::cbls::detail {
template <class T>
struct ZipVarOperand {
    static constexpr char kShape = 'v';
    static constexpr bool kIsArray = false;
    static constexpr bool kHasKeys = false;
    static constexpr std::size_t kInputCount = 1;
    static constexpr std::uint32_t kChannelCount = 0;
    using value_type = T;

    Var<T> var;

    static ZipVarOperand Bind(Model&, std::string_view, const Var<T>& var) { return {var}; }
    template <ScalarExpr E>
    static ZipVarOperand Bind(Model& model, std::string_view, const E& expr) {
        return {ToVar(model, expr)};
    }
    auto KeyInputs() const { return std::tie(var); }
    auto NodeInputs() const { return std::tie(var); }
    static std::tuple<> KeyParams() { return {}; }
    struct Captured {
        template <std::size_t Offset, class Refs, class Key>
        static const T& Read(const VarAccessor& va, const Refs& refs, Key) {
            return va.GetValue(std::get<Offset>(refs));
        }
        template <std::size_t Offset, class Refs>
        static bool AnyBroadcastChanged(const VarAccessor& va, const Refs& refs) {
            return va.IsChanged(std::get<Offset>(refs));
        }
    };
    Captured Capture() const { return {}; }
};

template <nacre::util::StrongIdType Key, class T>
struct ZipTableOperand {
    static constexpr char kShape = 't';
    static constexpr bool kIsArray = true;
    static constexpr bool kHasKeys = true;
    static constexpr std::size_t kInputCount = 0;
    static constexpr std::uint32_t kChannelCount = 0;
    using key_type = Key;
    using value_type = T;

    InternedConstant<nacre::util::IdVector<Key, T>> table;

    static ZipTableOperand Bind(Model&, std::string_view,
                                const InternedConstant<nacre::util::IdVector<Key, T>>& table) {
        return {table};
    }
    std::size_t Size() const { return table.value->size(); }
    static std::tuple<> KeyInputs() { return {}; }
    static std::tuple<> NodeInputs() { return {}; }
    std::tuple<ConstantId> KeyParams() const { return {table.id}; }
    struct Captured {
        std::shared_ptr<const nacre::util::IdVector<Key, T>> table;
        template <std::size_t Offset, class Refs>
        auto Keys(const Refs&) const {
            return table->GetKeys();
        }
        template <std::size_t Offset, class Refs>
        typename nacre::util::IdVector<Key, T>::const_reference Read(const VarAccessor&, const Refs&,
                                                                         const Key k) const {
            return (*table)[k];
        }
        template <std::size_t Offset, class Refs>
        static bool AnyBroadcastChanged(const VarAccessor&, const Refs&) {
            return false;
        }
    };
    Captured Capture() const { return {table.value}; }
};

template <class T>
struct ZipScalarOperand {
    static constexpr char kShape = 's';
    static constexpr bool kIsArray = false;
    static constexpr bool kHasKeys = false;
    static constexpr std::size_t kInputCount = 0;
    static constexpr std::uint32_t kChannelCount = 0;
    using value_type = T;

    T value;

    static ZipScalarOperand Bind(Model&, std::string_view, const T& value) { return {value}; }
    static std::tuple<> KeyInputs() { return {}; }
    static std::tuple<> NodeInputs() { return {}; }
    std::tuple<T> KeyParams() const { return {value}; }
    struct Captured {
        T value;
        template <std::size_t Offset, class Refs, class Key>
        const T& Read(const VarAccessor&, const Refs&, Key) const {
            return value;
        }
        template <std::size_t Offset, class Refs>
        static bool AnyBroadcastChanged(const VarAccessor&, const Refs&) {
            return false;
        }
    };
    Captured Capture() const { return {value}; }
};

template <IndexedExpr E>
struct ZipExprOperand {
    using Layout = IndexedLayout<E>;
    using Binding = decltype(BindIndexedExpr(std::declval<Model&>(), std::declval<const E&>()));

    static constexpr char kShape = 'e';
    static constexpr bool kIsArray = true;
    static constexpr bool kHasKeys = true;
    static constexpr std::size_t kInputCount = Layout::kLeaves;
    static constexpr std::uint32_t kChannelCount = Layout::kChannelCount;
    using key_type = typename Layout::Key;
    using value_type = typename E::value_type;

    Binding binding;

    static ZipExprOperand Bind(Model& model, std::string_view, const E& expr) { return {BindIndexedExpr(model, expr)}; }
    std::size_t Size() const { return binding.size; }
    auto KeyInputs() const { return binding.leaf_in.tuple_; }
    auto NodeInputs() const { return binding.in.tuple_; }
    std::tuple<std::string> KeyParams() const { return {binding.shape}; }
    struct Captured {
        E expr;
        template <std::size_t Offset, class Refs>
        auto Keys(const Refs& refs) const {
            return Layout::Keys(expr, SliceRefs<Offset, kInputCount>(refs));
        }
        template <std::size_t Offset, class Refs>
        value_type Read(const VarAccessor& va, const Refs& refs, const key_type k) const {
            return Layout::EvalCur(expr, va, SliceRefs<Offset, kInputCount>(refs), k);
        }
        template <std::size_t Offset, class Refs>
        static bool AnyBroadcastChanged(const VarAccessor& va, const Refs& refs) {
            return Layout::AnyScalarChanged(va, SliceRefs<Offset, kInputCount>(refs));
        }
    };
    Captured Capture() const { return {binding.expr}; }
};

template <class X>
struct ZipOperandOf {
    static constexpr bool kValid = false;
};
template <nacre::util::StrongIdType Key, class T>
struct ZipOperandOf<InternedConstant<nacre::util::IdVector<Key, T>>> {
    static constexpr bool kValid = true;
    using type = ZipTableOperand<Key, T>;
};
template <class T>
struct ZipOperandOf<Var<T>> {
    static constexpr bool kValid = true;
    using type = ZipVarOperand<T>;
};
template <nacre::util::DeterministicHashable T>
    requires(!IsVarLikeV<T>)
struct ZipOperandOf<T> {
    static constexpr bool kValid = true;
    using type = ZipScalarOperand<T>;
};
template <IndexedExpr E>
struct ZipOperandOf<E> {
    static constexpr bool kValid = true;
    using type = ZipExprOperand<E>;
};
template <ScalarExpr E>
struct ZipOperandOf<E> {
    static constexpr bool kValid = true;
    using type = ZipVarOperand<typename E::value_type>;
};
template <class X>
using ZipOperandT = typename ZipOperandOf<std::remove_cvref_t<X>>::type;

template <class... Xs>
concept ZipOperands =
    (ZipOperandOf<std::remove_cvref_t<Xs>>::kValid && ...) && (false || ... || ZipOperandT<Xs>::kHasKeys);

template <class Fn>
struct StatelessZipSpec {
    static std::tuple<> KeyParams() { return {}; }
    static Fn Build() { return Fn{}; }
};

struct IdentityFn {
    template <class V>
    V operator()(const V& v) const {
        return v;
    }
};

template <class View>
concept ReadsTriggers = requires(const View& view) { view.Triggers(); };

template <class Kernel, class... Ops>
struct ZipArrayImpl {
    static constexpr std::size_t kOperands = sizeof...(Ops);
    static constexpr std::size_t kInputCount = (std::size_t{0} + ... + Ops::kInputCount);
    static constexpr std::uint32_t kChannelCount = (std::uint32_t{0} + ... + Ops::kChannelCount);
    static constexpr std::array<std::size_t, kOperands> kOffsets = [] {
        std::array<std::size_t, kOperands> offsets{};
        std::size_t next = 0;
        std::size_t index = 0;
        ((offsets[index++] = next, next += Ops::kInputCount), ...);
        return offsets;
    }();
    static constexpr std::size_t kKeysFrom = [] {
        constexpr std::array<bool, kOperands> has_keys{Ops::kHasKeys...};
        std::size_t index = 0;
        while (!has_keys[index]) ++index;
        return index;
    }();
    using OpTuple = std::tuple<Ops...>;
    using Captures = std::tuple<typename Ops::Captured...>;
    using Key = typename std::tuple_element_t<kKeysFrom, OpTuple>::key_type;
    using Result = std::invoke_result_t<const Kernel&, const typename Ops::value_type&...>;

    template <class Op>
    static constexpr bool KeyMatches() {
        if constexpr (Op::kIsArray) {
            return std::is_same_v<typename Op::key_type, Key>;
        } else {
            return true;
        }
    }
    static_assert((KeyMatches<Ops>() && ...), "ZipArray の配列・定数の表・添字付きの式のキー型が一致しません。");

    static auto KeyInputsOf(const OpTuple& ops) { return KeyInputsImpl(ops, std::index_sequence_for<Ops...>{}); }
    template <std::size_t... I>
    static auto KeyInputsImpl(const OpTuple& ops, std::index_sequence<I...>) {
        return std::tuple_cat(std::get<I>(ops).KeyInputs()...);
    }
    static auto NodeInputsOf(const OpTuple& ops) { return NodeInputsImpl(ops, std::index_sequence_for<Ops...>{}); }
    template <std::size_t... I>
    static auto NodeInputsImpl(const OpTuple& ops, std::index_sequence<I...>) {
        return std::tuple_cat(std::get<I>(ops).NodeInputs()...);
    }
    static auto KeyParamsOf(const OpTuple& ops) { return KeyParamsImpl(ops, std::index_sequence_for<Ops...>{}); }
    template <std::size_t... I>
    static auto KeyParamsImpl(const OpTuple& ops, std::index_sequence<I...>) {
        return std::tuple_cat(std::get<I>(ops).KeyParams()...);
    }
    static Captures CaptureAll(const OpTuple& ops) { return CaptureImpl(ops, std::index_sequence_for<Ops...>{}); }
    template <std::size_t... I>
    static Captures CaptureImpl(const OpTuple& ops, std::index_sequence<I...>) {
        return Captures{std::get<I>(ops).Capture()...};
    }

    template <class Refs>
    static auto Keys(const Captures& caps, const Refs& refs) {
        return std::get<kKeysFrom>(caps).template Keys<kOffsets[kKeysFrom]>(refs);
    }

    static std::size_t ArraySize(const OpTuple& ops) { return std::get<kKeysFrom>(ops).Size(); }

    static void CheckSizes(const OpTuple& ops, const std::string_view label) {
        CheckSizesImpl(ops, label, ArraySize(ops), std::index_sequence_for<Ops...>{});
    }
    template <std::size_t... I>
    static void CheckSizesImpl(const OpTuple& ops, const std::string_view label, const std::size_t size,
                               std::index_sequence<I...>) {
        (CheckSizeAt<I>(ops, label, size), ...);
    }
    template <std::size_t I>
    static void CheckSizeAt(const OpTuple& ops, const std::string_view label, const std::size_t size) {
        if constexpr (std::tuple_element_t<I, OpTuple>::kIsArray) {
            if (std::get<I>(ops).Size() != size) [[unlikely]] {
                throw nacre::util::Exception(std::string(label) + " の配列・定数の表のサイズが一致しません。");
            }
        }
    }

    template <class Refs, class Dest>
    static void Write(const Kernel& kernel, const Captures& caps, VarAccessor& va, const Refs& refs, Dest& dest,
                      const Key k) {
        WriteImpl(kernel, caps, va, refs, dest, k, std::index_sequence_for<Ops...>{});
    }
    template <class Refs, class Dest, std::size_t... I>
    static void WriteImpl(const Kernel& kernel, const Captures& caps, VarAccessor& va, const Refs& refs, Dest& dest,
                          const Key k, std::index_sequence<I...>) {
        va.SetValue(dest[k], kernel(std::get<I>(caps).template Read<kOffsets[I]>(va, refs, k)...));
    }

    template <class Refs, class Dest>
    static void WriteAll(const Kernel& kernel, const Captures& caps, VarAccessor& va, const Refs& refs, Dest& dest) {
        for (const Key k : Keys(caps, refs)) Write(kernel, caps, va, refs, dest, k);
    }

    template <class Refs, class Dest, class WorkRefs>
    static void WriteAllWithWorks(const Kernel& kernel, const Captures& caps, VarAccessor& va, const Refs& refs,
                                  Dest& dest, const WorkRefs& work_refs) {
        const auto keys = Keys(caps, refs);
        auto* const scratch = kernel.BeginFullWrite(va, work_refs, keys.size());
        if (scratch == nullptr) {
            WriteAll(kernel, caps, va, refs, dest);
            return;
        }
        for (const Key k : keys) {
            WriteWithScratch(kernel, scratch, caps, va, refs, dest, k, std::index_sequence_for<Ops...>{});
        }
    }
    template <class Scratch, class Refs, class Dest, std::size_t... I>
    static void WriteWithScratch(const Kernel& kernel, Scratch& scratch, const Captures& caps, VarAccessor& va,
                                 const Refs& refs, Dest& dest, const Key k, std::index_sequence<I...>) {
        va.SetValue(dest[k],
                    kernel.EvaluateInFullWrite(*scratch, std::get<I>(caps).template Read<kOffsets[I]>(va, refs, k)...));
    }

    template <class Refs>
    static bool BroadcastChanged(const VarAccessor& va, const Refs& refs) {
        return BroadcastChangedImpl(va, refs, std::index_sequence_for<Ops...>{});
    }
    template <class Refs, std::size_t... I>
    static bool BroadcastChangedImpl(const VarAccessor& va, const Refs& refs, std::index_sequence<I...>) {
        return (std::tuple_element_t<I, OpTuple>::Captured::template AnyBroadcastChanged<kOffsets[I]>(va, refs) || ...);
    }

    template <class Refs, class Dest>
    static void WriteChanged(const Kernel& kernel, const Captures& caps, VarAccessor& va, const Refs& refs,
                             Dest& dest) {
        if constexpr (kChannelCount > 0) {
            const TriggerList& triggers = std::get<TriggerPosition<Refs>()>(refs).Triggers();
            for (const Key k : triggers.template DistinctIndicesIn<Key>(0, kChannelCount, Keys(caps, refs).size())) {
                Write(kernel, caps, va, refs, dest, k);
            }
        }
    }
    template <class Refs>
    static constexpr std::size_t TriggerPosition() {
        return []<std::size_t... P>(std::index_sequence<P...>) {
            constexpr std::array<bool, sizeof...(P)> readable{
                ReadsTriggers<std::remove_cvref_t<std::tuple_element_t<P, std::remove_cvref_t<Refs>>>>...};
            std::size_t first = 0;
            while (first < readable.size() && !readable[first]) ++first;
            return first;
        }(std::make_index_sequence<kInputCount>{});
    }
};

template <class Spec, class... Xs>
    requires ZipOperands<Xs...>
auto ZipArrayWith(Model& model, const std::string_view label, const Spec& spec, const Xs&... operands) {
    using Kernel = std::remove_cvref_t<decltype(spec.Build())>;
    using Impl = ZipArrayImpl<Kernel, ZipOperandT<Xs>...>;
    using Key = typename Impl::Key;
    using Res = typename Impl::Result;

    const typename Impl::OpTuple ops{ZipOperandT<Xs>::Bind(model, label, operands)...};
    const std::size_t size = Impl::ArraySize(ops);
    Impl::CheckSizes(ops, label);

    const std::string operand_kinds{ZipOperandT<Xs>::kShape...};
    const auto key_in = std::apply([](const auto&... xs) { return In(xs...); }, Impl::KeyInputsOf(ops));
    const InvariantKey key = std::apply(
        [&](const auto&... params) {
            return detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(label), key_in, operand_kinds,
                                                     params...);
        },
        std::tuple_cat(Impl::KeyParamsOf(ops), spec.KeyParams()));
    const auto make_out_vars = [&] {
        nacre::util::IdVector<Key, Var<Res>> vars(size);
        for (const auto k : vars.GetKeys())
            vars[k] = detail::DerivedKeyAccess::GetOrAddDerivedVar<Res>(model, key.Indexed(k.ToIndex()));
        return vars;
    };
    if (OutputArrayBuilt<Res>(model, key, size)) return IssueOutputArray(model, make_out_vars());

    auto kernel = spec.Build();
    const auto out_vars = make_out_vars();

    const auto node_in = std::apply([](const auto&... xs) { return In(xs...); }, Impl::NodeInputsOf(ops));
    const auto works = AddCoreWorks(model, std::type_identity<typename CoreWorkTypes<Kernel>::type>{});
    model.GetOrAddInvariant(
        detail::LibraryLabel(label), node_in, Out(out_vars), WorkOf(works),
        [kernel = std::move(kernel), caps = Impl::CaptureAll(ops)](
            VarAccessor& va, PropagationMode mode, const auto& input_refs, auto& output_refs, const auto& work_refs) {
            auto& [out_refs] = output_refs;
            const bool rewrite_all_keys = mode == PropagationMode::Full || Impl::BroadcastChanged(va, input_refs);
            if (rewrite_all_keys) [[unlikely]] {
                if constexpr (std::tuple_size_v<typename CoreWorkTypes<Kernel>::type> > 0) {
                    Impl::WriteAllWithWorks(kernel, caps, va, input_refs, out_refs, work_refs);
                } else {
                    Impl::WriteAll(kernel, caps, va, input_refs, out_refs);
                }
                return;
            }
            Impl::WriteChanged(kernel, caps, va, input_refs, out_refs);
        });

    return IssueOutputArray(model, out_vars);
}

template <IndexedExpr E>
VarArray<IndexKeyOfT<E>, typename E::value_type> IndexedToVar(Model& model, const E& expr) {
    return ZipArrayWith(model, "expr", StatelessZipSpec<IdentityFn>{}, expr);
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_ZIP_ARRAY_H
