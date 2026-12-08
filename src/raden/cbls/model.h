#ifndef RADEN_CBLS_MODEL_H
#define RADEN_CBLS_MODEL_H

#include <algorithm>
#include <boost/pfr/core.hpp>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/compile_phase.h"
#include "raden/cbls/detail/consistency_verifier.h"
#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/detail/dependency_diagnostics.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/env.h"
#include "raden/cbls/infeasibility_report.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/label.h"
#include "raden/cbls/logger_factory.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/node_handle.h"
#include "raden/cbls/solve_metrics.h"
#include "raden/cbls/solve_observer.h"
#include "raden/cbls/solve_report_observer.h"
#include "raden/cbls/solver_base.h"
#include "raden/cbls/symmetric.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var_adapter.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/work_handle.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/id_remapper.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"
#include "raden/version.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

class Model;

template <class Expr>
    requires ScalarExpr<std::remove_cvref_t<Expr>>
Var<typename std::remove_cvref_t<Expr>::value_type> ToVar(Model& model, const Expr& expr);

namespace detail {

template <class X>
concept InternableInput = InputDescriptor<X> && requires(Model& model, std::remove_cvref_t<X> descriptor) {
    InputTraits<std::remove_cvref_t<X>>::Intern(model, std::move(descriptor));
};

template <class... Xs>
inline constexpr bool kNeedsIntern = (InternableInput<Xs> || ...);

template <class X>
auto InternInput(Model& model, X&& input) {
    if constexpr (InternableInput<X>) {
        return InputTraits<std::remove_cvref_t<X>>::Intern(model, std::forward<X>(input));
    } else {
        return std::forward<X>(input);
    }
}

template <class... InputVar>
auto InternInputs(Model& model, InSpec<InputVar...> input_vars) {
    return std::apply([&model](auto&&... input) { return In(InternInput(model, std::move(input))...); },
                      std::move(input_vars.tuple_));
}

struct DefinitionValueAccess;
struct MoveOutputAccess;

struct ConditionHolds {
    template <class Inputs>
    bool operator()(const VarAccessor& va, PropagationMode, const Inputs& inputs) const {
        const auto& [condition] = inputs;
        return ReadCondition<true>(va.GetValue(condition));
    }
};

template <class Holds>
auto ViolationUnless(Holds holds) {
    return [holds = std::move(holds)](const VarAccessor& va, const PropagationMode mode,
                                      const auto& inputs) -> std::optional<std::string> {
        if (holds(va, mode, inputs)) return std::nullopt;
        return std::string{};
    };
}

}  // namespace detail

/**
 * @brief 最適化モデルのユーザー向けファサードクラス。
 *
 * 変数・ノード (操作・修正・不変量・制約・差分) の定義と、
 * ソルバーの設定・実行を統合する。
 * Optimize() で定義をコンパイルし求解を実行する。求解の後も定義を足して再求解でき、定義を変えた時点で
 * コンパイル済みの状態 (コンパイルの産物と基準状態) を捨てる。再求解は保存した初期値から始まる。決定変数の初期値は
 * 登録の引数だけで決まり、登録の後に変える入口は持たない。
 * @invariant 基準状態があるのはコンパイル済みの間だけである。
 * @invariant 内部で例外が発生した場合、モデルは無効状態となる。
 *            速やかにプログラムを終了させること。
 * @note スレッド安全性: 単一 Model インスタンスへの並行アクセスは非対応 (定義変更・
 *       Optimize() 実行・状態参照のいずれも外部同期が必要)。異なる Model インスタンス
 *       は互いに独立で並行使用可能。
 */
class Model {
   public:
    using InitialPropagationHook = std::function<void(const Model&)>;

    /**
     * @brief モデルを構築する。
     * @note ロガーは構築時に環境設定から確定する。ログの出力先や有効/無効はモデルを構築する前に設定すること。
     *   登録時の診断 (生成規模が大きいなど) は構築直後から出力されうる。
     */
    Model(const Env& env)
        : env_(env), model_definition_(env_), logger_(CreateLogger("raden::model", env.GetSettings())) {}

    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;
    Model(Model&&) = delete;
    Model& operator=(Model&&) = delete;

    ModelId GetModelId() const noexcept { return model_definition_.GetModelId(); }

    /**
     * @brief ID 型 `T` のキー空間を宣言し、発行する。
     * @param size 有効な ID は `[0, size)`。
     * @post `GetKeySpace<T>()` が本返り値と等しい空間を返す。
     * @throws raden::util::Exception 同一 ID 型が異なる
     *         サイズで宣言済みの場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <raden::util::StrongIdType T>
    KeySpace<T> DeclareKeySpace(const std::size_t size) {
        DiscardCompiledModel(__func__);
        return model_definition_.DeclareKeySpace<T>(size);
    }

    /**
     * @brief 採番済みの `IdRemapper` を ID 型 `T` のキー空間として宣言し、発行する。
     * @return サイズは `remapper.size()`。
     * @post `remapper.IsFrozen()` が `true` となる。
     * @throws raden::util::Exception 同一 ID 型が異なる
     *         サイズで宣言済みの場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class Original, raden::util::StrongIdType T>
    KeySpace<T> DeclareKeySpace(raden::util::IdRemapper<Original, T>& remapper) {
        DiscardCompiledModel(__func__);
        return model_definition_.DeclareKeySpace(remapper);
    }

    /**
     * @brief 宣言済みのキー空間を返す。
     * @throws raden::util::Exception 未宣言の場合。
     */
    template <raden::util::StrongIdType T>
    KeySpace<T> GetKeySpace() const {
        return model_definition_.GetKeySpace<T>();
    }

    /**
     * @brief キー空間 K の全キーを走る添字を発行する。
     * @return 配列 x を `x[t]` と引くと、キーごとに評価される要素ごとの式になる。
     * @throws raden::util::Exception K のキー空間が未宣言の場合。
     */
    template <raden::util::StrongIdType K>
    ::raden::cbls::Each<K> Each() const {
        return model_definition_.Each<K>();
    }

    /**
     * @brief キー付きの決定変数を定義し、変数配列として返す。
     *
     * 変数 1 つあたりの意味論は AddDecisionVar に等しい。
     * @tparam T 変数の値型、または行の表の型。分割の配列は AddPartitionSetVarArray / AddPartitionSequenceVarArray で
     *         生成する。
     * @param name 表示専用で、一意でなくてよい。指定すると各変数は `name[キー番号]` (入れ子は `name[i][j]`)、
     *        空なら各変数は `v<id>`。
     * @return 行の表を値に持つ表は、行ごとの変数配列を値に持つ入れ子の配列になる。表が空なら要素 0 個の発行済みの
     *         配列になる。
     * @post キー空間 K は要素数で宣言済みになる (宣言済みなら大きさを照合する)。入れ子なら行のキー空間も同様だが、
     *       外側が空なら行のキー空間は宣言しない。
     * @throws raden::util::Exception 行の大きさが揃っていない場合、キー空間が別の大きさで宣言済みの場合、値の
     *         キーの型のキー空間が呼ぶ前に未宣言の場合 (表が空でも、配列のキー型と同じでも)、要素の初期値の検査に
     *         通らない場合 (AddDecisionVar と同じ)。
     * @complexity O(要素の総数)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T, raden::util::StrongIdType K>
        requires(!PartitionArrayMember<T>)
    detail::VarArrayOfTableT<K, T> AddDecisionVarArray(const raden::util::IdVector<K, T>& initial_values,
                                                       const std::string_view name = {}) {
        DiscardCompiledModel(__func__);
        return model_definition_.AddDecisionVarArray<T>(initial_values, name);
    }

    /**
     * @brief キー付きの派生変数を定義し、変数配列として返す。
     *
     * 各要素の値は、その要素を出力に持つ Invariant が決める。
     * @param name 表示専用で、一意でなくてよい。指定すると各変数は `name[キー番号]`、空なら各変数は `v<id>`。
     * @post キー空間 K は要素数で宣言済みになる (宣言済みなら大きさを照合する)。
     * @throws raden::util::Exception K のキー空間が別の大きさで宣言済みの場合。
     * @complexity O(count)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T, raden::util::StrongIdType K>
        requires(!PartitionArrayMember<T>)
    VarArray<K, T> AddDerivedVarArray(const std::size_t count, const std::string_view name = {}) {
        DiscardCompiledModel(__func__);
        return model_definition_.AddDerivedVarArray<T, K>(count, name);
    }

    /**
     * @brief 既存の変数の表を検査して変数配列にする。
     * @param vars 同じ変数を複数のキーに置いてよい。表は複製して取り込むので、呼んだ後に表を書き換えても配列は
     *        変わらない。
     * @post キー空間 K は要素数で宣言済みになる (宣言済みなら大きさを照合する)。
     * @throws raden::util::Exception 未定義の変数か別モデルの変数を含む場合 (最初に見つかったキーを示す)、K の
     *         キー空間が別の大きさで宣言済みの場合。
     * @complexity O(要素数)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T, raden::util::StrongIdType K>
        requires(!PartitionArrayMember<T>)
    VarArray<K, T> CollectVarArray(const raden::util::IdVector<K, Var<T>>& vars) {
        DiscardCompiledModel(__func__);
        return model_definition_.CollectVarArray(vars);
    }

    /**
     * @brief 定数の表を定数配列として定義する。
     *
     * 内容が同じ配列は同じ識別子と実体を共有する (内容で畳めない値型を除く) ので、同じ表を何度定義してもよい。
     * @return 行の表を値に持つ表は入れ子の配列になる。表が空なら要素 0 個の発行済みの配列になる。
     * @post キー空間 K は要素数で宣言済みになる (宣言済みなら大きさを照合する)。入れ子なら行のキー空間も同様だが、
     *       外側が空なら行のキー空間は宣言しない。
     * @throws raden::util::Exception 行の大きさが揃っていない場合、キー空間が別の大きさで宣言済みの場合、値の
     *         キーの型のキー空間が呼ぶ前に未宣言の場合 (表が空でも、配列のキー型と同じでも)、要素の検査に通らない
     *         場合 (AddConst と同じ)。
     * @complexity O(要素数)。2 次元以上の表は、行の先頭の列 (R は最後の軸を除く軸の幅の積で 8R バイト、値型が bool
     *   なら 16R バイト) を入れ子の段ごとに 1 度作り、この配列を最後の軸で引く選択のすべてが共有する。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <raden::util::StrongIdType K, class V>
        requires CblsConstType<detail::TableCellT<V>>
    detail::ConstArrayOfTableT<K, V> AddConstArray(raden::util::IdVector<K, V> table) {
        DiscardCompiledModel(__func__);
        return model_definition_.AddConstArray(std::move(table));
    }

    /**
     * @brief 最後の 2 軸が対称な正方行列をなす定数の表を、対称性を確かめてから定数配列として定義する。
     *
     * 対の評価 (PairwiseSum) のコスト行列はこれで発行する。表の検査と発行は AddConstArray と同じで、識別子と実体は
     * 同じ内容を AddConstArray で発行した配列と共有する。
     * @return 行列 1 枚なら `Symmetric<ConstArray<K, ConstArray<K, V>>>`、行列を要素に持つ入れ子の表なら、その入れ子の
     *   定数配列を包んだ `Symmetric`。
     * @throws raden::util::Exception AddConstArray が送出する場合。
     * @throws raden::util::Exception 行列のどれかが対称でない場合 (定数配列は発行済みのまま残る)。
     * @complexity O(要素数)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <raden::util::StrongIdType K, class V>
        requires CblsConstType<detail::TableCellT<V>> && std::equality_comparable<detail::TableCellT<V>> &&
                 detail::kSquareInnermostV<detail::ConstArrayOfTableT<K, V>>
    Symmetric<detail::ConstArrayOfTableT<K, V>> AddSymmetricConstArray(raden::util::IdVector<K, V> table) {
        return detail::SymmetricIssuer::Issue(AddConstArray(std::move(table)));
    }

    /**
     * @brief 値を定数として定義する。T を省けば値の型の定数になる。
     *
     * 内容が同じ定数は同じ識別子と実体を共有する (内容で畳めない値型を除く) ので、同じ値を何度定義してもよい。
     * @throws raden::util::Exception 浮動小数 (optional と、浮動小数を要素に持つ範囲の要素を含む) の値が
     *         非有限の場合、値の型が含むキーの型のキー空間が未宣言の場合 (値が std::nullopt や空の範囲でも)、キーの値
     *         (`K` / `std::optional<K>`) か範囲の要素がキー空間の範囲外の場合。検査の規則は決定変数の初期値
     *         (AddDecisionVar) と同じ。
     * @complexity O(値の大きさ)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T = void, class U = T>
        requires CblsConstType<detail::DecisionValueT<T, U>> && (std::is_void_v<T> || CblsSettableFrom<U, T>)
    Const<detail::DecisionValueT<T, U>> AddConst(U value) {
        using R = detail::DecisionValueT<T, U>;
        R typed = detail::MakeSettable<R>(value);
        DiscardCompiledModel(__func__);
        return model_definition_.AddConst(std::move(typed));
    }

    /**
     * @brief 定数の構造体のメンバをまとめて定数として定義する。
     *
     * 生の版 `D<RawOf>` から定数の版 `D<ConstOf>` へ写す。W で包んだメンバ (`D<RawOf>` と `D<ConstOf>` で型が違う
     * メンバ) は、表 (`IdVector`) なら AddConstArray、それ以外は AddConst で定義する。W で書いた同じ形の構造体
     * `E<W>` のメンバは、`E<RawOf>` を `E<ConstOf>` へ同じ規則で再帰に写す。W で包まないメンバ (`E<RawOf>` と固定
     * したメンバを含む) は値をそのまま移す。メンバは宣言の順 (入れ子は深さ優先) に定義する。
     * @throws raden::util::Exception メンバの定義が送出した場合 (AddConstArray / AddConst と同じ)。最初に送出した
     *         メンバで止まり、それより前のメンバは定義済みのまま残る。
     * @complexity O(全メンバの要素数)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     * @note 1 段の構造体のメンバ数は Boost.PFR が取り出せる上限までで、超えるとコンパイルエラーになる。超えるなら
     *       意味のまとまりで入れ子に分ける (総数には上限が無い)。
     */
    template <template <template <class> class> class D>
        requires(std::is_aggregate_v<D<RawOf>> && std::is_aggregate_v<D<ConstOf>>)
    D<ConstOf> AddConsts(D<RawOf> raw) {
        DiscardCompiledModel(__func__);
        return AddConstStruct(raw);
    }

   private:
    template <template <template <class> class> class D>
        requires(std::is_aggregate_v<D<RawOf>> && std::is_aggregate_v<D<ConstOf>>)
    D<ConstOf> AddConstStruct(D<RawOf>& raw) {
        return AddConstMembers<D>(raw, std::make_index_sequence<boost::pfr::tuple_size_v<D<RawOf>>>{});
    }

    template <template <template <class> class> class D, std::size_t... I>
    D<ConstOf> AddConstMembers(D<RawOf>& raw, std::index_sequence<I...>) {
        return D<ConstOf>{
            AddConstMember<boost::pfr::tuple_element_t<I, D<ConstOf>>>(std::move(boost::pfr::get<I>(raw)))...};
    }

    template <class Out, class In>
    Out AddConstMember(In value) {
        if constexpr (std::is_same_v<In, Out>) {
            return value;
        } else if constexpr (requires {
                                 { AddConstStruct(value) } -> std::same_as<Out>;
                             }) {
            return AddConstStruct(value);
        } else if constexpr (detail::IsConstArrayV<Out>) {
            return AddConstArray(std::move(value));
        } else {
            return AddConst(std::move(value));
        }
    }

   public:
    /**
     * @brief 共有実体を intern し、モデル内の実体とその識別子を返す。
     *
     * 決定的ハッシュと `==` を持つ型なら、内容が等しい定数は何回登録しても実体 1 部に畳まれる。
     * 持たない型は登録ごとに別実体・別識別子になる。
     * @param value 既存実体が無い場合は複製せずそのまま取り込む。
     * @return 識別子は、内容が異なれば (畳めない型では登録が異なれば) 必ず異なる。
     * @throws raden::util::Exception `value` が空の場合、または同一アドレスが異なる型で intern 済みの場合。
     * @complexity プール実体そのものの再 intern と畳めない型は O(1)。畳める型のそれ以外は `T` の内容量に
     *   対して線形 (内容ハッシュと、ハッシュが一致した実体との内容比較)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T>
    InternedConstant<T> InternConstant(std::shared_ptr<const T> value) {
        DiscardCompiledModel(__func__);
        return model_definition_.InternConstant<T>(std::move(value));
    }

    /**
     * @brief 定数データを intern し、モデル内の実体とその識別子を返す。
     * @param value 共有実体へムーブで取り込んでから intern する。
     * @complexity 畳める型は `T` の内容量に対して線形 (内容ハッシュ)、畳めない型は O(1)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T>
    InternedConstant<T> InternConstant(T value) {
        DiscardCompiledModel(__func__);
        return model_definition_.InternConstant<T>(std::move(value));
    }

    /**
     * @brief 決定変数を定義する。T を省けば初期値の型の変数になる。
     * @tparam T 分割の配列は AddPartitionSetVarArray / AddPartitionSequenceVarArray で生成する。
     * @param initial_value 別のモデルの求解後の値 (`GetValue` の参照) をそのまま渡してよい。
     * @param name 表示専用で、一意でなくてよい。空なら `v<id>`。
     * @throws raden::util::Exception 浮動小数 (optional と、浮動小数を要素に持つ範囲の要素を含む) の初期値が
     *         非有限の場合、初期値の型が含むキーの型のキー空間が未宣言の場合 (値が std::nullopt や空の範囲でも)、
     *         キーの値か範囲の要素がキー空間の範囲外の場合。検査の規則は定数 (AddConst) と同じ。
     * @complexity O(初期値の大きさ)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     * @note 探索が書き換えるかどうかは Move または追随ノード (Repair / Choice) の有無で決まり、
     *       宣言では区別しない。どちらも張らないことで値を固定した決定変数も本 API で定義する。
     */
    template <class T = void, class U = T>
        requires(VarValue<detail::DecisionValueT<T, U>> && !PartitionArrayMember<detail::DecisionValueT<T, U>> &&
                 (std::is_void_v<T> || CblsSettableFrom<U, T>))
    Var<detail::DecisionValueT<T, U>> AddDecisionVar(U initial_value, const std::string_view name = {}) {
        using R = detail::DecisionValueT<T, U>;
        R value = detail::MakeSettable<R>(initial_value);
        DiscardCompiledModel(__func__);
        return model_definition_.AddDecisionVar<R>(std::move(value), name);
    }

    /**
     * @brief 派生変数を定義する。
     *
     * 値は生産者 (Invariant) が決めるので、初期値を取らない。生産者を持たない派生変数は、コンパイルの時点で
     * 送出する。
     * @param name 表示専用で、一意でなくてよい。空なら `v<id>`。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <VarValue T>
        requires(!PartitionArrayMember<T>)
    Var<T> AddDerivedVar(const std::string_view name = {}) {
        DiscardCompiledModel(__func__);
        return model_definition_.GetVarDefManager().AddDerivedVar<T>(name);
    }

    /**
     * @brief 変数の種別を返す。
     * @throws raden::util::Exception 別モデル発行の変数、または変数が未定義の場合。
     */
    template <class T>
    VarKind GetVarKind(const Var<T>& var) const {
        model_definition_.CheckHandleModelId(var);
        return model_definition_.GetVarDefManager().GetVarKind(var);
    }

    /**
     * @brief 変数配列が本モデルで発行されたものかを検証する (別モデル発行・未発行の配列の混用検出)。
     * @throws raden::util::Exception array の発行元モデルが本モデルと一致しない場合 (別モデルで発行された配列、
     *         または既定構築した未発行の配列)。
     * @complexity O(1)。
     */
    template <raden::util::StrongIdType K, class T>
    void CheckHandleModelId(const VarArray<K, T>& array) const {
        model_definition_.CheckHandleModelId(array);
    }

    /**
     * @brief 定数配列が本モデルで発行されたものかを検証する (別モデル発行・未発行の配列の混用検出)。
     * @throws raden::util::Exception array の発行元モデルが本モデルと一致しない場合 (別モデルで発行された配列、
     *         または既定構築した未発行の配列)。
     * @complexity O(1)。
     */
    template <raden::util::StrongIdType K, class V>
    void CheckHandleModelId(const ConstArray<K, V>& array) const {
        model_definition_.CheckHandleModelId(array);
    }

    /**
     * @brief 定数が本モデルで発行されたものかを検証する (別モデル発行・未発行の定数の混用検出)。
     * @throws raden::util::Exception constant が既定構築した未発行の定数の場合、または別モデルで発行された場合。
     * @complexity O(1)。
     */
    template <class T>
    void CheckHandleModelId(const Const<T>& constant) const {
        model_definition_.CheckHandleModelId(constant);
    }

    /**
     * @brief キー空間が本モデルで宣言されたものかを検証する (別モデル宣言・未発行のキー空間の混用検出)。
     * @throws raden::util::Exception key_space が既定構築した未発行のキー空間の場合、または別モデルで宣言された
     *         場合。
     * @complexity O(1)。
     */
    template <raden::util::StrongIdType K>
    void CheckHandleModelId(const KeySpace<K>& key_space) const {
        model_definition_.CheckHandleModelId(key_space);
    }

    /**
     * @brief 初期伝播の完了直後に呼ばれる処理を積む。
     *
     * 初期解の評価・整合性チェック・求解の前処理で、初期解が制約を満たしたときに積んだ順に呼ばれる
     * (初期解が制約に違反すれば、呼ばずに実行不能を返す)。
     * @param hook 契約違反を見つけたときは例外を送出してよい。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    void AddInitialPropagationHook(InitialPropagationHook hook) {
        DiscardCompiledModel(__func__);
        initial_hooks_.push_back(std::move(hook));
    }

   private:
    template <class... InputVar, class... Params>
    detail::InvariantKey MakeKey(Label label, const InSpec<InputVar...>& input_vars, const Params&... params) {
        static_assert((!std::same_as<Params, raden::util::ContentDigest> && ...),
                      "内容ハッシュ (ContentHash の値) は params に渡せません。内容の異なる値のハッシュが衝突すると"
                      "不変量を黙って共有します。内容そのものを渡してください (内容で intern した識別子になります)。");
        static_assert((detail::InvariantKeyParam<Params> && ...),
                      "キーに畳み込めない型 (ラムダ・関数オブジェクト等) が params に含まれています。"
                      "ロジックの識別が必要な場合は一意な識別文字列を params に渡してください。");
        if constexpr (detail::kNeedsIntern<InputVar...>) {
            return MakeBoundKey(label, detail::InternInputs(*this, input_vars), BindKeyParam(params)...);
        } else {
            return MakeBoundKey(label, input_vars, BindKeyParam(params)...);
        }
    }

    template <class... InputVar>
    detail::InvariantKey MakeUniqueKey(Label label, const InSpec<InputVar...>& input_vars) {
        detail::IdentityRecord record = [&] {
            if constexpr (detail::kNeedsIntern<InputVar...>) {
                return MakeBoundRecord(label, detail::InternInputs(*this, input_vars));
            } else {
                return MakeBoundRecord(label, input_vars);
            }
        }();
        record.AddUniqueSerial(unique_key_serial_++);
        return detail::InvariantKey(std::move(record), std::string(label.Text()));
    }

    template <class P>
    decltype(auto) BindKeyParam(const P& param) {
        if constexpr (detail::ExactKeyValue<P>) {
            return (param);
        } else {
            return InternConstant<P>(param).id;
        }
    }

    template <class... InputVar, detail::ExactKeyValue... Params>
    detail::InvariantKey MakeBoundKey(Label label, const InSpec<InputVar...>& input_vars, const Params&... params) {
        detail::IdentityRecord record = MakeBoundRecord(label, input_vars);
        (record.AddValue(params), ...);
        return detail::InvariantKey(model_definition_.InternIdentityRecord(std::move(record)),
                                    std::string(label.Text()));
    }

    template <class... InputVar>
    detail::IdentityRecord MakeBoundRecord(Label label, const InSpec<InputVar...>& input_vars) const {
        if (label.Text().empty()) [[unlikely]] {
            throw raden::util::Exception("冪等性キーの label が空です。");
        }
        model_definition_.CheckHandleModelId(input_vars);
        detail::IdentityRecord record;
        record.AddLabel(label);
        std::apply([&record](const auto&... inputs) { (detail::AppendInputIdentity(record, inputs), ...); },
                   input_vars.tuple_);
        return record;
    }

    template <class T>
        requires(!PartitionArrayMember<T>)
    Var<T> AddDerivedVar(const detail::InvariantKey& key) {
        DiscardCompiledModel(__func__);
        return model_definition_.GetVarDefManager().AddDerivedVar<T>(key);
    }

    template <class T>
        requires(!PartitionArrayMember<T>)
    Var<T> GetOrAddDerivedVar(const detail::InvariantKey& key) {
        DiscardCompiledModel(__func__);
        return model_definition_.GetVarDefManager().GetOrAddDerivedVar<T>(key);
    }

    template <class T>
    bool HasVar(const detail::InvariantKey& key) const {
        return model_definition_.GetVarDefManager().HasVar<T>(key);
    }

   public:
    /**
     * @brief ワーク変数を定義する。
     * @param initial_value `GetValue` の参照をそのまま渡してよい。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <WorkValue T>
    WorkHandle<T> AddWork(T initial_value = T{}) {
        DiscardCompiledModel(__func__);
        return model_definition_.GetWorkDefManager().AddWork<T>(initial_value);
    }

    /**
     * @brief 変数に名前 (表示名) と説明 (人が読む文) を組で付け、変数をそのまま返す。
     *
     * 名前は表示 (ログ・エラーメッセージ・ダンプ) にだけ使い、一意でなくてよい。説明はモデル定義の Markdown の説明の
     * 列に出る。何度でも上書きでき、ヘルパーが返した変数にも付けられる。説明を省けば、前に付けた説明は消える。
     * 冪等性で共有された変数に付けると、共有するすべての利用箇所の表示が変わる。
     * @throws raden::util::Exception var が別モデル / 未初期化の場合、または名前が空の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class T>
    Var<T> SetName(const Var<T> var, std::string name, std::string description = {}) {
        DiscardCompiledModel(__func__);
        model_definition_.CheckHandleModelId(var);
        model_definition_.GetVarDefManager().SetName(var, std::move(name), std::move(description));
        return var;
    }

    /**
     * @brief 変数配列の各要素に `name[キー番号]` (入れ子は `name[i][j]`) の名前と同じ説明を付け、配列をそのまま返す。
     * @throws raden::util::Exception 配列が別モデル / 未発行の場合、または名前が空の場合。
     * @complexity O(要素の総数)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <raden::util::StrongIdType K, class T>
    VarArray<K, T> SetName(const VarArray<K, T>& array, const std::string_view name,
                           const std::string_view description = {}) {
        DiscardCompiledModel(__func__);
        model_definition_.CheckHandleModelId(array);
        if (name.empty()) [[unlikely]] {
            throw raden::util::Exception("変数の名前が空です。");
        }
        for (const K key : array.GetKeys()) {
            SetName(array[key], detail::ElementName(name, key), std::string(description));
        }
        return array;
    }

    /**
     * @brief 定数 (`Const<T>`・`ConstArray<K, V>`) に名前と説明を組で付け、定数をそのまま返す。
     *
     * 名前と説明はモデル定義の Markdown の定数の節に出て、式の中の定数の葉の名前になる (式を登録した後に付けても
     * 出る)。スカラーの数と数の optional の定数の葉は、名前を付けても値の字句で描く。内容で畳まれた定数 (同じ識別子)
     * に付けると、共有するすべての利用箇所の表示が変わる。説明を省けば、前に付けた説明は消える。
     * @throws raden::util::Exception 定数が別モデル / 未発行の場合、または名前が空の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class C>
        requires requires(const C& constant) {
            { constant.GetConstantId() } -> std::same_as<ConstantId>;
            { constant.GetModelId() } -> std::same_as<ModelId>;
        }
    C SetName(const C& constant, std::string name, std::string description = {}) {
        DiscardCompiledModel(__func__);
        model_definition_.SetConstantName(constant, std::move(name), std::move(description));
        return constant;
    }

    /**
     * @brief 変数の名前 (表示名) を返す。
     * @return 付けていなければ `v<id>`、ヘルパーが作った変数はそのラベル。
     * @throws raden::util::Exception var が別モデル / 未初期化の場合。
     */
    template <class T>
    std::string GetName(const Var<T> var) const {
        model_definition_.CheckHandleModelId(var);
        return model_definition_.GetVarDefManager().GetName(var);
    }

    /**
     * @brief 決定変数の保存した初期値を返す。求解の前後で同じ値を返す。
     * @throws raden::util::Exception var が別モデル / 未初期化の場合、または派生変数の場合。
     */
    template <class T>
    const T& GetInitialValue(const Var<T> var) const {
        model_definition_.CheckHandleModelId(var);
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        if (var_def_manager.GetVarKind(var) != VarKind::Decision) [[unlikely]] {
            throw raden::util::Exception("変数(" + var_def_manager.GetName(var) +
                                             ")は派生変数です。値は生産者が決めるため、初期値を持ちません。");
        }
        return var_def_manager.GetInitialValue(var);
    }

    /** @brief 構築時に確定したロガーを返す。 */
    spdlog::logger& GetLogger() const noexcept { return *logger_; }

    /**
     * @brief 変数の現在値を返す。
     *
     * 基準状態があればその値 (求解の後は最良解、`Evaluate` の後は初期の伝播を終えた初期解の値) を返す。基準状態が
     * 無ければ (未評価・未求解、定義の変更で基準状態を捨てた後、初期解の違反で `Status::InFeasible` に終わった後)、
     * 決定変数は初期値を返し、派生変数は送出する。違反の診断は `GetInfeasibilityReport` が返す。反復上限が正の
     * 整合性チェックの後の基準状態は、初期解でも最適解でもない中間状態 (検証で蓄積された状態) であり、その値を
     * 意味のある解として扱ってはならない。
     * @return 基準状態の値を指すときは、基準状態を捨てるまで有効。
     * @throws raden::util::Exception var が別モデル / 未初期化の場合、または基準状態が無いときに var が派生変数の
     *         場合。
     */
    template <class T>
    const T& GetValue(const Var<T> var) const {
        model_definition_.CheckHandleModelId(var);
        if (model_state_standard_) {
            return model_state_standard_->GetVarRuntimeManager().GetValue(var);
        }
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        if (var_def_manager.GetVarKind(var) != VarKind::Decision) [[unlikely]] {
            throw raden::util::Exception(
                "基準状態がありません。派生変数(" + var_def_manager.GetName(var) +
                ")の値は Evaluate() か Optimize() が基準状態を作った後に読んでください。初期解の違反で止まった後は "
                "GetInfeasibilityReport() で違反を調べてください。");
        }
        return var_def_manager.GetInitialValue(var);
    }

    /**
     * @brief 基準状態の目的関数値を返す。
     * @return `Evaluate` の後は初期解、`Optimize` の後は最良解の値。
     * @throws raden::util::Exception 基準状態が無い場合 (未評価・未求解、定義の変更で捨てた後、初期解の違反で
     *         止まった後)。
     */
    double GetObjectiveValue() const {
        if (!model_state_standard_) {
            throw raden::util::Exception(
                "基準状態がありません。Evaluate() か Optimize() の後に目的関数値を取得してください。");
        }
        return model_state_standard_->GetObjective().GetValue();
    }

    /**
     * @brief 式の現在値を返す。
     *
     * 葉の変数の現在値 (`GetValue(var)` と同じ基準: 基準状態があればその値、無ければ決定変数の初期値) で式を
     * 評価する。変数は生成しない。
     * @throws raden::util::Exception 式が別モデルの変数・定数を参照する場合、単一のキーで引いた表の要素 (`w[k]`) を
     *         含む場合 (値は `ToVar` してから読む)、式のキーのリテラルが宣言済みのキー空間の範囲外の場合、基準状態が
     *         無いときに式が派生変数を読む場合。
     *         Debug ビルドでは式の評価が契約違反 (0 除算・非有限値・オーバーフロー) を検出した場合。
     */
    template <class E>
        requires ScalarExpr<E>
    auto GetValue(const E& expr) const {
        model_definition_.CheckHandleModelId(expr);
        detail::ConstCheck{GetModelId(), this}.Expr(expr);
        return InputTraits<E>::Read(*this, expr);
    }

    /**
     * @brief 添字付きの式の全キーの現在値を返す。
     *
     * 葉の変数の現在値 (`GetValue(var)` と同じ基準) で式を全キーについて評価する。ノードも変数も生成しない
     * (`ToVar(model, expr)` で実体化した変数群と同じ値になる)。
     * @return キー列は式の配列の大きさから。式の value_type が optional なら optional のまま。
     * @throws raden::util::Exception 式が別モデルの変数・定数配列を参照する場合、配列の大きさが一致しない場合、
     *         単一のキーで引いた表の要素 (`w[k]`) を含む場合、式のキーのリテラルが宣言済みのキー空間の範囲外の場合、
     *         または基準状態が無いときに式が派生変数を読む場合。Debug ビルドでは式の評価が契約違反 (0 除算・非有限値・
     *         オーバーフロー) を検出した場合。
     * @complexity O(N × 式ノード数) (N は配列の大きさ)。
     */
    template <class E>
        requires IndexedExpr<E>
    raden::util::IdVector<IndexKeyOfT<E>, typename E::value_type> GetValue(const E& expr) const {
        model_definition_.CheckHandleModelId(detail::CollectVars(expr));
        detail::ConstCheck{GetModelId(), this}.Expr(expr);
        return detail::ReadIndexedExpr(*this, expr);
    }

    /** @brief 操作 (Move) ノードを既定の語のラベルで登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... TrackVar, class... PeekVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Move> AddMove(double selection_weight, const TrackSpec<TrackVar...>& track_vars,
                                       const PeekSpec<PeekVar...>& peek_vars, const OutSpec<OutputVar...>& output_vars,
                                       const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return AddMove(ToLowerString(NodeType::Move), selection_weight, track_vars, peek_vars, output_vars, work_vars,
                       std::forward<F>(func));
    }

    /**
     * @brief 操作 (Move) ノードをラベル指定で登録する。
     *
     * 同じ引数で 2 度呼ぶと別の 2 ノードになる (値は正しく、その操作の選出重みが合算される)。
     * @param label 名前の初期値。
     * @param track_vars 変数の変化に出力を追随させる入力で、追随は同じ出力変数を持つ Repair が担う。
     * @param peek_vars Move の駆動時にその瞬間の値を読むだけで、出力を追随させない。
     * @param func 近傍操作を行うユーザー関数
     *   `(VarAccessor&, rng, input_refs, output_refs, work_refs) -> bool`。入力参照は追跡入力・覗き見
     *   入力の順に連結して渡される。操作を行えたなら true、行えなかったなら false を返す。false を返した試行は、
     *   書き込んだ分を含めて伝播の前に全体が巻き戻り、次の試行で操作を選び直す。
     * @throws raden::util::Exception 追跡・覗き見入力に自身の出力変数が含まれる、出力変数に派生変数が含まれる、
     *         出力変数を Invariant が既に出力している、label が空、selection_weight が負か非有限、または仕様が
     *         別モデル / 未初期化の変数かハンドルを含む場合。
     * @throws raden::util::Exception 出力変数に同じ変数が 2 度以上含まれる場合 (重複を含む配列を出力に置いた
     *         場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... TrackVar, class... PeekVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Move> AddMove(Label label, double selection_weight, const TrackSpec<TrackVar...>& track_vars,
                                       const PeekSpec<PeekVar...>& peek_vars, const OutSpec<OutputVar...>& output_vars,
                                       const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        CheckNodeSpecs(track_vars, peek_vars, output_vars, work_vars);
        ThrowIfDerivedOutput(NodeType::Move, output_vars);
        return model_definition_.GetNodeDefManager().AddMoveNode(label, selection_weight, track_vars, peek_vars,
                                                                 output_vars, work_vars, std::forward<F>(func));
    }

    /** @brief 修正 (Repair) ノードを既定の語のラベルで登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Repair> AddRepair(const InSpec<InputVar...>& input_vars,
                                           const OutSpec<OutputVar...>& output_vars,
                                           const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return AddRepair(ToLowerString(NodeType::Repair), input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /**
     * @brief 修正 (Repair) ノードをラベル指定で登録する。
     * @param label 名前の初期値。
     * @param func 修正操作を行うユーザー関数
     *   `(VarAccessor&, rng, input_refs, output_refs, work_refs) -> bool`。修正できたなら true、
     *   できなかったなら書き込む前に false を返す。
     * @throws raden::util::Exception label が空、出力変数に共存できない生産者が既にある、出力変数に派生変数が
     *         含まれる、または仕様が別モデル / 未初期化の変数かハンドルを含む場合。
     * @throws raden::util::Exception 出力変数に同じ変数が 2 度以上含まれる場合 (重複を含む配列を出力に置いた
     *         場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Repair> AddRepair(Label label, const InSpec<InputVar...>& input_vars,
                                           const OutSpec<OutputVar...>& output_vars,
                                           const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        return AddNode<NodeType::Repair>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /** @brief 修正 (Repair) ノードを既定の語のラベルで冪等に登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Repair> GetOrAddRepair(const InSpec<InputVar...>& input_vars,
                                                const OutSpec<OutputVar...>& output_vars,
                                                const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return GetOrAddRepair(ToLowerString(NodeType::Repair), input_vars, output_vars, work_vars,
                              std::forward<F>(func));
    }

    /**
     * @brief 修正 (Repair) ノードをラベル指定で冪等に登録し、そのハンドルを返す。
     * @param label 新規登録時のみ使う名前の初期値。
     * @param func 既存ノードがある場合は評価されない。
     * @return 出力変数の並びと完全一致する Repair が既にあれば既存のもの。
     * @throws raden::util::Exception 既存生産者があるときにその入力構成が今回の要求と一致しない場合、出力変数に
     *         派生変数が含まれる場合、または仕様が別モデル / 未初期化の変数かハンドルを含む場合。新規登録になるとき
     *         は `AddRepair` と同じ (出力の一部だけに共存できない生産者がある場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Repair> GetOrAddRepair(Label label, const InSpec<InputVar...>& input_vars,
                                                const OutSpec<OutputVar...>& output_vars,
                                                const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        return GetOrAddNode<NodeType::Repair>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /**
     * @brief 変数を出力に含む Repair ノードが登録済みかを判定する。
     * @return 該当変数を出力する Repair 生産者が存在すれば true。複数の変数を出力する Repair ノードの 1 変数でも true。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class T>
    bool HasRepair(const Var<T>& output_var) const {
        return HasProducer<NodeType::Repair>(output_var);
    }

    /**
     * @brief 出力変数集合と完全一致する Repair ノードが登録済みかを判定する。
     * @return 出力集合が完全一致 (順序を含む) する Repair ノードが存在すれば true。要求が既存ノードの出力の部分集合や
     *         上位集合なら false。空集合は false。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class... OutputVar>
    bool HasRepair(const OutSpec<OutputVar...>& output_vars) const {
        return HasProducer<NodeType::Repair>(output_vars);
    }

    /** @brief 選択 (Choice) ノードを既定の語のラベルで登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Choice> AddChoice(const InSpec<InputVar...>& input_vars,
                                           const OutSpec<OutputVar...>& output_vars,
                                           const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return AddChoice(ToLowerString(NodeType::Choice), input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /**
     * @brief 選択 (Choice) ノードをラベル指定で登録する。
     *
     * 選択ノードは候補を 1 つずつ試し、下流の制約失敗を受けて選び直す choice point であり、
     * 走査戦略 (候補の順序・上限) はユーザー関数が担う。
     * @param label 名前の初期値。
     * @param func 1 候補試行を行うユーザー関数
     *   `(VarAccessor&, rng, input_refs, output_refs, work_refs, attempt) -> ChoiceAttemptResult`。
     *   attempt 番目の候補を出力変数へ書き込んで Applied、書き込んだ候補が最後の候補なら AppliedAndExhausted
     *   (choice point を閉じる)、書き込まずに次の候補へ進むなら Rejected、候補が尽きたなら Exhausted を返す。
     *   attempt == 0 で作業変数上の走査状態を初期化し直すこと。
     *   Rejected / Exhausted は出力変数へ書き込む前に返すこと (巻き戻しを伴わない契約)。
     * @throws raden::util::Exception label が空、出力変数に共存できない生産者が既にある、出力変数に派生変数が
     *         含まれる、または仕様が別モデル / 未初期化の変数かハンドルを含む場合。
     * @throws raden::util::Exception 出力変数に同じ変数が 2 度以上含まれる場合 (重複を含む配列を出力に置いた
     *         場合を含む)。
     * @throws raden::util::Exception (Debug 限定) 伝播の中で、func が Rejected / Exhausted を返しながら変数を
     *         書き込んだ場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Choice> AddChoice(Label label, const InSpec<InputVar...>& input_vars,
                                           const OutSpec<OutputVar...>& output_vars,
                                           const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        return AddNode<NodeType::Choice>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /** @brief 選択 (Choice) ノードを既定の語のラベルで冪等に登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Choice> GetOrAddChoice(const InSpec<InputVar...>& input_vars,
                                                const OutSpec<OutputVar...>& output_vars,
                                                const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return GetOrAddChoice(ToLowerString(NodeType::Choice), input_vars, output_vars, work_vars,
                              std::forward<F>(func));
    }

    /**
     * @brief 選択 (Choice) ノードをラベル指定で冪等に登録し、そのハンドルを返す。
     * @param label 新規登録時のみ使う名前の初期値。
     * @param func 既存ノードがある場合は評価されない。契約は `AddChoice` と同じ。
     * @return 出力変数の並びと完全一致する Choice が既にあれば既存のもの。
     * @throws raden::util::Exception 既存生産者があるときにその入力構成が今回の要求と一致しない場合、出力変数に
     *         派生変数が含まれる場合、または仕様が別モデル / 未初期化の変数かハンドルを含む場合。新規登録になるとき
     *         は `AddChoice` と同じ (出力の一部だけに共存できない生産者がある場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Choice> GetOrAddChoice(Label label, const InSpec<InputVar...>& input_vars,
                                                const OutSpec<OutputVar...>& output_vars,
                                                const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        return GetOrAddNode<NodeType::Choice>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    /**
     * @brief 変数を出力に含む Choice ノードが登録済みかを判定する。
     * @return 該当変数を出力する Choice 生産者が存在すれば true。複数の変数を出力する Choice ノードの 1 変数でも true。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class T>
    bool HasChoice(const Var<T>& output_var) const {
        return HasProducer<NodeType::Choice>(output_var);
    }

    /**
     * @brief 出力変数集合と完全一致する Choice ノードが登録済みかを判定する。
     * @return 出力集合が完全一致 (順序を含む) する Choice ノードが存在すれば true。要求が既存ノードの出力の部分集合や
     *         上位集合なら false。空集合は false。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class... OutputVar>
    bool HasChoice(const OutSpec<OutputVar...>& output_vars) const {
        return HasProducer<NodeType::Choice>(output_vars);
    }

    /** @brief bool 変数を条件とする制約 (Constr) ノードを既定の語のラベルで登録する。ほかはラベル指定版と同じ。 */
    template <BoolCondition C>
    NodeHandle<NodeType::Constr> AddConstr(const Var<C>& condition) {
        return AddConstr(ToLowerString(NodeType::Constr), condition);
    }

    /**
     * @brief bool 変数を条件とする制約 (Constr) ノードをラベル指定で登録する。
     *
     * 条件が偽になると伝播は失敗し Rollback される。optional<bool> の変数では nullopt を満たすと読む (欠損を違反に
     * するなら HasValue を別の制約に置く)。同じ条件を 2 度登録すると別の 2 ノードになる (判定は変わらず、評価が
     * 2 度走る)。
     * @param label 名前の初期値。
     * @throws raden::util::Exception label が空、または条件が別モデル / 未初期化の変数の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <BoolCondition C>
    NodeHandle<NodeType::Constr> AddConstr(Label label, const Var<C>& condition) {
        DiscardCompiledModel(__func__);
        const auto in = In(condition);
        CheckNodeSpecs(in);
        return model_definition_.GetNodeDefManager().AddConstrNode(label, in, detail::ConditionHolds{});
    }

    /**
     * @brief bool 式を条件とする制約 (Constr) ノードを登録する。
     *
     * 伝播ごとに式を評価して判定する。変数は生成しない。optional<bool> の式では
     * nullopt を満たすと読み、`AddConstr(ValueOr(expr, true))` と同じノードになる (欠損を違反にするなら
     * `ValueOr(expr, false)` か `HasValue` を書く)。ノードのラベル (名前の初期値) は式の形で、変数は `v<id>` で
     * 描く。
     * @throws raden::util::Exception 式が別モデル / 未初期化の変数を参照する場合、式のキーのリテラルが宣言済みの
     *         キー空間の範囲外の場合 (登録時。Release でも)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class Expr>
        requires ScalarExpr<std::remove_cvref_t<Expr>> && BoolCondition<typename std::remove_cvref_t<Expr>::value_type>
    NodeHandle<NodeType::Constr> AddConstr(const Expr& expr) {
        DiscardCompiledModel(__func__);
        if constexpr (raden::util::IsOptionalV<typename std::remove_cvref_t<Expr>::value_type>) {
            return AddConstr(ValueOr(expr, true));
        } else {
            const auto in = detail::InternInputs(*this, In(expr));
            std::string label;
            detail::ExprToString(std::get<0>(in.tuple_), label,
                                 [](const auto& h) { return detail::VarIdToken(h.GetVarId()); });
            CheckNodeSpecs(in);
            auto& node_def_manager = model_definition_.GetNodeDefManager();
            const auto handle =
                node_def_manager.AddConstrNode(detail::LibraryLabel(label), in, detail::ConditionHolds{});
            node_def_manager.SetExprLabel(
                handle.GetNodeId(),
                detail::MakeExprLabel(std::get<0>(in.tuple_), [](const auto& h) { return h.GetVarId(); }));
            return handle;
        }
    }

    /**
     * @brief bool の定数を条件とする制約 (Constr) ノードを登録する (固定した変数と同じ読み。定数の式の版と同じ
     *        ノード)。nullopt は満たすと読む。
     * @throws raden::util::Exception 未発行の定数か、別モデルで発行した定数の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <BoolCondition C>
    NodeHandle<NodeType::Constr> AddConstr(const Const<C>& condition) {
        return AddConstr(detail::WrapOperand(condition));
    }

    /**
     * @brief bool の添字付きの式を「全キーで真」の制約として登録する。
     *
     * Constr ノード 1 つで判定し、変数は生成しない。optional<bool> の添字付きの式では nullopt の要素を満たすと読み、
     * `AddConstr(ValueOr(cond, true))` と同じノードになる。
     * @throws raden::util::Exception 配列が空 / サイズ不一致の場合、または式が別モデル / 未初期化の変数を参照
     *         する場合。
     * @complexity 初回 O(N × 式ノード数)、差分更新 O(Σ|変更キー| × 式ノード数)。スカラーの葉が変わった伝播は
     *   全キーを評価する (O(N × 式ノード数))。
     *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
     *   葉の数 1〜8 (典型 1〜2)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class Expr>
        requires IndexedExpr<std::remove_cvref_t<Expr>> && BoolCondition<typename std::remove_cvref_t<Expr>::value_type>
    NodeHandle<NodeType::Constr> AddConstr(const Expr& cond) {
        DiscardCompiledModel(__func__);
        if constexpr (raden::util::IsOptionalV<typename std::remove_cvref_t<Expr>::value_type>) {
            return AddConstr(ValueOr(cond, true));
        } else {
            auto binding = detail::BindIndexedExpr(*this, cond);
            CheckNodeSpecs(binding.in);
            auto holds = detail::IndexedConstrFunc(binding.expr);
            auto& node_def_manager = model_definition_.GetNodeDefManager();
            const auto handle =
                node_def_manager.AddConstrNode(detail::LibraryLabel(binding.shape), binding.in, std::move(holds),
                                               detail::IndexedViolatedKeysFunc(std::move(binding.expr)));
            node_def_manager.SetExprLabel(handle.GetNodeId(), std::move(binding.label));
            return handle;
        }
    }

    /**
     * @brief Move が守るべき性質 (契約) を bool 式で宣言する。Move の手が伝播を終えた状態で式が偽なら、Debug で
     *        送出する。
     *
     * 同じ変数を複数の Move が書くとき、ある Move が前提にする性質を別の Move が壊していないかを、壊した手の直後に
     * 捕まえるために使う。制約 (`AddConstr`) との違いは次のとおり。
     * - 制約は探索の条件で、偽なら手を棄却して探索を続ける。契約は Move の正しさの条件で、偽なら Move の誤りとして
     *   止める。
     * - 契約は Debug だけで張る。Release では何もしない (引数も検査しない) ので、探索の速さと結果は変わらない。
     *
     * 照らすのは、Move の手の伝播が成功して終わった状態だけである。伝播の途中で選択 (Choice) の後戻りが捨てた状態と、
     * 制約が棄却した手の状態は照らさない。契約の入力が変わった手でだけ評価する。初期解 (解の取り込みを含む) も照らす。
     * 契約は手の棄却も候補の選び直しも起こさない。選択 (Choice) が契約を破る候補を書けば、ほかの候補なら守れる
     * ときでも送出する。
     *
     * 契約は Move の引数でなく別の宣言にする。契約は変数の性質で、同じ変数を書く複数の Move が 1 つを共有し、契約を
     * 持たない Move もあるからである。破れの報告は、手を打った Move と契約の両方を名前で指す。
     * optional<bool> の式の nullopt は満たすと読む。
     * @param label 契約の名前で、報告に載る。
     * @throws raden::util::Exception (Debug 限定) label が空、式が別モデル / 未初期化の変数を参照する場合
     *         (登録時)。
     * @throws raden::util::Exception (Debug 限定) 評価・求解・`ConsistencyCheck` の中で、Move の手の後か初期解で
     *         条件が偽の場合。文言は `契約 "<label>" が Move "<Move の名前>" の手の後で破れました` (初期解は
     *         `初期解が契約 "<label>" を満たしません`) に、入力の値を添える。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する
     *       (Debug 限定)。
     * @note Debug では契約 1 つが制約 (Constr) の種別のノード 1 つになり、ノードの一覧と DumpObserver の制約の表に
     *       載る。
     */
    template <class Expr>
        requires ScalarExpr<std::remove_cvref_t<Expr>> && BoolCondition<typename std::remove_cvref_t<Expr>::value_type>
    void AddMoveContract([[maybe_unused]] Label label, [[maybe_unused]] const Expr& holds) {
        if constexpr (raden::kIsDebug) {
            if constexpr (raden::util::IsOptionalV<typename std::remove_cvref_t<Expr>::value_type>) {
                AddMoveContract(label, ValueOr(holds, true));
            } else {
                DiscardCompiledModel(__func__);
                const auto in = detail::InternInputs(*this, In(holds));
                CheckNodeSpecs(in);
                model_definition_.GetNodeDefManager().AddMoveContractNode(
                    label, in, detail::ViolationUnless(detail::ConditionHolds{}));
            }
        }
    }

    /**
     * @brief Move が守るべき性質 (契約) を、全キーで真であるべき bool の添字付きの式で宣言する。
     *
     * スカラーの式の版と同じく、Debug だけで張り、Move の手が伝播を終えた状態を照らす。破れの報告は偽になったキーと
     * その要素の値を載せる。optional<bool> の要素の nullopt は満たすと読む。
     * @param label 契約の名前で、報告に載る。
     * @throws raden::util::Exception (Debug 限定) label が空、配列が空・サイズ不一致の場合、または式が別モデル /
     *         未初期化の変数を参照する場合 (登録時)。
     * @throws raden::util::Exception (Debug 限定) Move の手の後か初期解で、偽のキーがある場合。
     * @complexity 評価は `AddConstr` の添字付きの式の版と同じ (差分更新 O(Σ|変更キー| × 式ノード数))。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する
     *       (Debug 限定)。
     */
    template <class Expr>
        requires IndexedExpr<std::remove_cvref_t<Expr>> && BoolCondition<typename std::remove_cvref_t<Expr>::value_type>
    void AddMoveContract([[maybe_unused]] Label label, [[maybe_unused]] const Expr& holds) {
        if constexpr (raden::kIsDebug) {
            if constexpr (raden::util::IsOptionalV<typename std::remove_cvref_t<Expr>::value_type>) {
                AddMoveContract(label, ValueOr(holds, true));
            } else {
                DiscardCompiledModel(__func__);
                auto binding = detail::BindIndexedExpr(*this, holds);
                CheckNodeSpecs(binding.in);
                auto find_violation = detail::ViolationUnless(detail::IndexedConstrFunc(binding.expr));
                model_definition_.GetNodeDefManager().AddMoveContractNode(
                    label, binding.in, std::move(find_violation),
                    detail::IndexedViolatedKeysFunc(std::move(binding.expr)));
            }
        }
    }

    /**
     * @brief Move が守るべき性質 (契約) を、破れを説明する関数で宣言する。式で書けない性質に使う。
     *
     * スカラーの式の版と同じく、Debug だけで張り、Move の手が伝播を終えた状態を照らす。
     * @tparam F 関数オブジェクト型 `std::string (const VarAccessor&, inputs)`。
     * @param label 契約の名前で、報告に載る。
     * @param describe_violation 入力を読んで、成り立てば空文字、破れていれば破れの説明を返す関数。説明は報告の
     *   `破れました: ` の後に載る。
     * @throws raden::util::Exception (Debug 限定) label が空、入力が別モデル / 未初期化の変数の場合 (登録時)。
     * @throws raden::util::Exception (Debug 限定) Move の手の後か初期解で、関数が空でない文字列を返した場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する
     *       (Debug 限定)。
     */
    template <class F, class... InputVar>
    void AddMoveContract([[maybe_unused]] Label label, [[maybe_unused]] const InSpec<InputVar...>& input_vars,
                         [[maybe_unused]] F&& describe_violation) {
        if constexpr (raden::kIsDebug) {
            DiscardCompiledModel(__func__);
            CheckNodeSpecs(input_vars);
            model_definition_.GetNodeDefManager().AddMoveContractNode(
                label, input_vars,
                [describe = std::forward<F>(describe_violation)](const VarAccessor& va, PropagationMode,
                                                                 const auto& inputs) -> std::optional<std::string> {
                    std::string description = describe(va, inputs);
                    if (description.empty()) return std::nullopt;
                    return description;
                });
        }
    }

   private:
    template <class... Specs>
    void CheckNodeSpecs(const Specs&... specs) const {
        (model_definition_.CheckHandleModelId(specs), ...);
    }

    template <class... OutputVar>
    void ThrowIfDerivedOutput(const NodeType type, const OutSpec<OutputVar...>& output_vars) const {
        for (const VarId var_id : detail::VarUtility::CollectVarIds(output_vars)) {
            ThrowIfDerivedOutputVar(type, var_id);
        }
    }

    void ThrowIfDerivedOutputVar(const NodeType type, const VarId var_id) const {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        if (var_def_manager.GetVarKind(var_id) != VarKind::Derived) return;
        throw raden::util::Exception("派生変数(" + var_def_manager.GetName(var_id) + ")を " +
                                         std::string(ToLowerString(type)) +
                                         " の出力に置いています。Move・Repair・Choice が書き換えるのは決定変数で、"
                                         "派生変数の値は生産者の不変量が決めます。");
    }

    template <NodeType K, class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<K> RegisterNode(Label label, const InSpec<InputVar...>& input_vars,
                               const OutSpec<OutputVar...>& output_vars, const WorkSpec<WorkVar...>& work_vars,
                               F&& func) {
        auto& node_def_manager = model_definition_.GetNodeDefManager();
        if constexpr (K == NodeType::Repair) {
            return node_def_manager.AddRepairNode(label, input_vars, output_vars, work_vars, std::forward<F>(func));
        } else if constexpr (K == NodeType::Choice) {
            return node_def_manager.AddChoiceNode(label, input_vars, output_vars, work_vars, std::forward<F>(func));
        } else {
            static_assert(K == NodeType::Invariant,
                          "出力変数で引き当てる種別 (Repair / Choice / Invariant) に限ります。");
            return node_def_manager.AddInvariantNode(label, input_vars, output_vars, work_vars, std::forward<F>(func));
        }
    }

    template <NodeType K, class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<K> AddNode(Label label, const InSpec<InputVar...>& input_vars, const OutSpec<OutputVar...>& output_vars,
                          const WorkSpec<WorkVar...>& work_vars, F&& func) {
        CheckNodeSpecs(input_vars, output_vars, work_vars);
        if constexpr (detail::IsFollowerType(K)) ThrowIfDerivedOutput(K, output_vars);
        return RegisterNode<K>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    template <NodeType K, class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<K> GetOrAddNode(Label label, const InSpec<InputVar...>& input_vars,
                               const OutSpec<OutputVar...>& output_vars, const WorkSpec<WorkVar...>& work_vars,
                               F&& func) {
        CheckNodeSpecs(input_vars, output_vars, work_vars);
        if constexpr (detail::IsFollowerType(K)) ThrowIfDerivedOutput(K, output_vars);
        auto& node_def_manager = model_definition_.GetNodeDefManager();
        if (const auto reused = node_def_manager.template FindReusableProducer<K>(input_vars, output_vars)) {
            return *reused;
        }
        return RegisterNode<K>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
    }

    template <NodeType K, class T>
    bool HasProducer(const Var<T>& output_var) const {
        model_definition_.CheckHandleModelId(output_var);
        return model_definition_.GetNodeDefManager().HasProducerOfType(output_var, K);
    }

    template <NodeType K, class... OutputVar>
    bool HasProducer(const OutSpec<OutputVar...>& output_vars) const {
        model_definition_.CheckHandleModelId(output_vars);
        return model_definition_.GetNodeDefManager().template HasExactProducer<K>(output_vars);
    }

   public:
    /** @brief 不変量 (Invariant) ノードを既定の語のラベルで登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Invariant> AddInvariant(const InSpec<InputVar...>& input_vars,
                                                 const OutSpec<OutputVar...>& output_vars,
                                                 const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return AddInvariant(ToLowerString(NodeType::Invariant), input_vars, output_vars, work_vars,
                            std::forward<F>(func));
    }

    /**
     * @brief 不変量 (Invariant) ノードをラベル指定で登録する。
     * @param label 名前の初期値。
     * @param func 戻り値は読まず、Invariant は伝播を失敗させない (手を棄却するなら Constr を使う)。関数が送出した
     *   例外は伝播を止め、呼び出し元へそのまま伝わる。
     * @throws raden::util::Exception label が空、出力変数に共存できない生産者が既にある、または仕様が別モデル /
     *         未初期化の変数かハンドルを含む場合。
     * @throws raden::util::Exception 出力変数に同じ変数が 2 度以上含まれる場合 (重複を含む配列を出力に置いた
     *         場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
        requires(InvariantInput<InputVar> && ...)
    NodeHandle<NodeType::Invariant> AddInvariant(Label label, const InSpec<InputVar...>& input_vars,
                                                 const OutSpec<OutputVar...>& output_vars,
                                                 const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        if constexpr (detail::kNeedsIntern<InputVar...>) {
            return AddNode<NodeType::Invariant>(label, detail::InternInputs(*this, input_vars), output_vars, work_vars,
                                                std::forward<F>(func));
        } else {
            return AddNode<NodeType::Invariant>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
        }
    }

    /** @brief 不変量 (Invariant) ノードを既定の語のラベルで冪等に登録する。ほかはラベル指定版と同じ。 */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
        requires(sizeof...(OutputVar) > 0)
    NodeHandle<NodeType::Invariant> GetOrAddInvariant(const InSpec<InputVar...>& input_vars,
                                                      const OutSpec<OutputVar...>& output_vars,
                                                      const WorkSpec<WorkVar...>& work_vars, F&& func) {
        return GetOrAddInvariant(ToLowerString(NodeType::Invariant), input_vars, output_vars, work_vars,
                                 std::forward<F>(func));
    }

    /**
     * @brief 不変量 (Invariant) ノードをラベル指定で冪等に登録し、そのハンドルを返す。出力の無い Invariant は
     *        `AddInvariant` で登録する。
     * @param label 新規登録時のみ使う名前の初期値。
     * @param func 既存ノードがある場合は評価されない。契約は `AddInvariant` と同じ。
     * @return 出力変数の並びと完全一致する Invariant が既にあれば既存のもの。
     * @throws raden::util::Exception 既存生産者があるときにその入力構成が今回の要求と一致しない場合、または仕様が
     *         別モデル / 未初期化の変数かハンドルを含む場合。新規登録になるときは `AddInvariant` と同じ (出力の一部
     *         だけに共存できない生産者がある場合を含む)。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
        requires((InvariantInput<InputVar> && ...) && sizeof...(OutputVar) > 0)
    NodeHandle<NodeType::Invariant> GetOrAddInvariant(Label label, const InSpec<InputVar...>& input_vars,
                                                      const OutSpec<OutputVar...>& output_vars,
                                                      const WorkSpec<WorkVar...>& work_vars, F&& func) {
        DiscardCompiledModel(__func__);
        if constexpr (detail::kNeedsIntern<InputVar...>) {
            return GetOrAddNode<NodeType::Invariant>(label, detail::InternInputs(*this, input_vars), output_vars,
                                                     work_vars, std::forward<F>(func));
        } else {
            return GetOrAddNode<NodeType::Invariant>(label, input_vars, output_vars, work_vars, std::forward<F>(func));
        }
    }

    /**
     * @brief 変数を出力に含む Invariant ノードが登録済みかを判定する。
     * @return 該当変数を出力する Invariant 生産者が存在すれば true。複数の変数を出力する Invariant ノードの 1 変数
     *         でも true。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class T>
    bool HasInvariant(const Var<T>& output_var) const {
        return HasProducer<NodeType::Invariant>(output_var);
    }

    /**
     * @brief 出力変数集合と完全一致する Invariant ノードが登録済みかを判定する。
     * @return 出力集合が完全一致 (順序を含む) する Invariant ノードが存在すれば true。要求が既存ノードの出力の
     *         部分集合や上位集合なら false。空集合は false。
     * @throws raden::util::Exception 変数が別モデル / 未初期化の場合。
     */
    template <class... OutputVar>
    bool HasInvariant(const OutSpec<OutputVar...>& output_vars) const {
        return HasProducer<NodeType::Invariant>(output_vars);
    }

    /**
     * @brief ノードに名前 (表示名) と説明 (人が読む文) を組で付け、ハンドルをそのまま返す。
     *
     * 名前は表示 (ログ・エラーメッセージ・求解統計) にだけ使い、一意でなくてよい。付けなければラベルが名前になる。
     * 説明はモデル定義の Markdown の説明の列に出る。何度でも上書きでき、説明を省けば、前に付けた説明は消える。
     * @throws raden::util::Exception ハンドルが別モデル / 未初期化の場合、または名前が空の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <NodeType K>
    NodeHandle<K> SetName(const NodeHandle<K> node_handle, std::string name, std::string description = {}) {
        DiscardCompiledModel(__func__);
        model_definition_.CheckHandleModelId(node_handle);
        model_definition_.GetNodeDefManager().SetName(node_handle, std::move(name), std::move(description));
        return node_handle;
    }

    /**
     * @brief ノードの名前 (表示名) を返す。
     * @return 付けていなければラベル。
     * @throws raden::util::Exception ハンドルが別モデル / 未初期化の場合。
     */
    template <NodeType K>
    std::string GetName(const NodeHandle<K> node_handle) const {
        model_definition_.CheckHandleModelId(node_handle);
        return model_definition_.GetNodeDefManager().GetNodeName(node_handle.GetNodeId());
    }

    /**
     * @brief 最小化する目的変数を設定する。整数の変数は `SetObjective(Cast<double>(x))` で double の式にして渡す。
     * @throws raden::util::Exception objective_var が別モデル / 未初期化の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    void SetObjective(const Var<double> objective_var) {
        DiscardCompiledModel(__func__);
        model_definition_.CheckHandleModelId(objective_var);
        model_definition_.GetVarDefManager().SetObjective(objective_var);
    }

    /**
     * @brief 式テンプレートから目的変数を設定する。
     *
     * `SetObjective(ToVar(model, expr))` と同じ。整数の式は `Cast<double>` で double にして渡す。
     * @throws raden::util::Exception `ToVar` が送出する場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    template <class Expr>
        requires ScalarExpr<std::remove_cvref_t<Expr>> &&
                 std::same_as<typename std::remove_cvref_t<Expr>::value_type, double>
    void SetObjective(const Expr& expr) {
        DiscardCompiledModel(__func__);
        SetObjective(ToVar(*this, expr));
    }

    /**
     * @brief 定数を目的に設定する (固定した変数と同じ読み。定数の式の版と同じノード)。
     * @throws raden::util::Exception 未発行の定数か、別モデルで発行した定数の場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     */
    void SetObjective(const Const<double>& objective) {
        DiscardCompiledModel(__func__);
        SetObjective(detail::WrapOperand(objective));
    }

    /**
     * @brief ソルバーを設定する。
     * @post 直前の `Optimize` が探索していたなら、その求解メトリクスは捨てる。
     * @throws raden::util::Exception param の検証 (`Validate`) に通らない場合。送出時は設定も求解メトリクスも
     *         変わらない。
     */
    template <typename SolverT>
    void SetSolver(const typename SolverT::Param& param) {
        static_assert(std::is_base_of_v<SolverBase, SolverT>, "SolverTはSolverBaseの派生クラスでなければなりません。");
        auto solver = std::make_unique<SolverT>();
        solver->SetParam(std::make_unique<typename SolverT::Param>(param));
        solver_ = std::move(solver);
        if (metrics_source_ == MetricsSource::Solver) {
            metrics_source_ = MetricsSource::None;
        }
    }

    /**
     * @brief 設定済みのソルバーを返す。
     * @throws raden::util::Exception ソルバー未設定、または型不一致の場合。
     */
    template <typename SolverT>
    SolverT& GetSolver() {
        if (!solver_) {
            throw raden::util::Exception("ソルバーが設定されていません。");
        }
        auto* p = dynamic_cast<SolverT*>(solver_.get());
        if (!p) {
            throw raden::util::Exception("ソルバーの型が一致しません。");
        }
        return *p;
    }
    /**
     * @brief 設定済みのソルバーを返す。
     * @throws raden::util::Exception ソルバー未設定、または型不一致の場合。
     */
    template <typename SolverT>
    const SolverT& GetSolver() const {
        if (!solver_) {
            throw raden::util::Exception("ソルバーが設定されていません。");
        }
        const auto* p = dynamic_cast<const SolverT*>(solver_.get());
        if (!p) {
            throw raden::util::Exception("ソルバーの型が一致しません。");
        }
        return *p;
    }

    /**
     * @brief 求解オブザーバを構築して登録する。
     *
     * 登録したオブザーバは求解の節目 (開始・チェックポイント・最良解更新・終了) で呼ばれ、
     * `ObservationView` を通じて変数値と目的関数値を読める。登録の有無で探索の挙動は変わらない。
     * オブザーバはモデルが構築・所有し、モデルと同時に破棄される。
     * @return 後続の登録では無効化しない。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
     * @note 通知順は登録順。既定の進捗オブザーバは常にユーザー登録分より先に呼ばれる。
     */
    template <typename ObserverT, typename... Args>
    ObserverT& AddSolveObserver(Args&&... args) {
        static_assert(std::is_base_of_v<SolveObserver, ObserverT>,
                      "ObserverTはSolveObserverの派生クラスでなければなりません。");
        DiscardCompiledModel(__func__);
        auto observer = std::make_unique<ObserverT>(std::forward<Args>(args)...);
        ObserverT& observer_ref = *observer;
        solve_observers_.push_back(std::move(observer));
        return observer_ref;
    }

    /**
     * @brief 直前の `Optimize` の求解メトリクスを返す。
     * @return 次の `Optimize` まで有効 (探索した `Optimize` の後は `SetSolver` でも無効になる)。探索した `Optimize`
     *         の後はソルバーが記録した値。探索の無かった (選出できる Move が無い) 後は探索 0 回の値で、
     *         ソルバーが未設定でも読める。探索 0 回の値は、状態が `Status::Optimal`、回数と時間が 0、
     *         初期と最良の目的関数値が初期解の値、`solve_stats` が全ノードの行 0。
     * @throws raden::util::Exception `Optimize` が未実行の場合、直前の `Optimize` が初期解の違反で止まった場合、
     *         または探索した `Optimize` の後に `SetSolver` でソルバーを設定し直した場合。
     * @note 定義の変更と `ConsistencyCheck`・`Evaluate` では捨てない。
     */
    const SolveMetricsBase& GetSolveMetrics() const {
        switch (metrics_source_) {
            case MetricsSource::Solver:
                return solver_->GetMetrics();
            case MetricsSource::NoSearch:
                return *no_search_metrics_;
            case MetricsSource::None:
                break;
        }
        throw raden::util::Exception(
            "直前の Optimize() の求解メトリクスがありません (未実行、初期解の違反で停止、またはその後の SetSolver)。");
    }

    /**
     * @brief 直前の `Optimize` の求解メトリクスをソルバー固有型で返す。
     * @return 次の `Optimize` か `SetSolver` まで有効。
     * @throws raden::util::Exception 基底型の `GetSolveMetrics` が送出する場合、直前の `Optimize` が
     *         探索しなかった場合 (ソルバー固有のメトリクスが無い)、または記録済みメトリクスが
     *         SolverT::Metrics へキャストできない場合。
     */
    template <typename SolverT>
    const typename SolverT::Metrics& GetSolveMetrics() const {
        if (metrics_source_ == MetricsSource::NoSearch) {
            throw raden::util::Exception(
                "直前の Optimize() は探索しなかったため、ソルバー固有の求解メトリクスはありません。");
        }
        GetSolveMetrics();
        return solver_->GetMetrics<typename SolverT::Metrics>();
    }

    /**
     * @brief 直前の評価・求解・整合性チェックが初期解の違反で止まったときの報告を返す。
     * @return 直前の `Evaluate` / `Optimize` / `ConsistencyCheck` が初期解の違反 (`Status::InFeasible`) で止まったなら
     *         報告、それ以外 (未実行・初期解が実行可能・違反以外の理由の失敗) なら nullopt。
     * @post 次の `Evaluate` / `Optimize` / `ConsistencyCheck` が基準状態を準備し始めた時点で nullopt に戻る。
     */
    const std::optional<InfeasibilityReport>& GetInfeasibilityReport() const noexcept { return infeasibility_report_; }

    /**
     * @brief 初期解を評価する。
     *
     * 定義をコンパイルし、保存した初期値から基準状態を作って初期の伝播を行う。探索も整合性の検証もしない。
     * @return 初期解が制約を満たせば true。違反していれば false (違反の報告は `GetInfeasibilityReport`)。
     * @post モデルはコンパイル済みとなる (初期解が違反の場合を含む)。true を返したなら、基準状態は初期の伝播を終えた
     *       初期解で、`GetValue` と `GetObjectiveValue` はその値を返す。
     * @throws raden::util::Exception 変数が未登録、変数の依存関係に循環がある場合。初期解の
     *         目的関数値が非有限 (NaN / ±Inf) の場合。初期伝播後に呼ぶ処理 (AddInitialPropagationHook。派生変数の
     *         候補集合と初期値の照合など) が送出した場合 (透過。初期解が制約を満たすときだけ呼ぶ)。
     * @throws raden::util::Exception ノードの入力と出力に同じ変数がある場合、Move の伝播が同じ変数を書く追随ノード
     *         (Repair / Choice) へ届きうる場合、Move の Track / Peek の宣言と追随ノードの構成が食い違う場合、または
     *         変数の宣言種別 (決定 / 派生) と生産者が食い違う場合。
     * @throws raden::util::Exception (Debug 限定) 初期解が Move の契約 (`AddMoveContract`) を破る場合。
     * @note ソルバーを要さず、求解メトリクスを変えない。コンパイル済みなら、コンパイル済みの状態を捨て、
     *       警告を書いてからコンパイルし直す。
     */
    [[nodiscard]] bool Evaluate() {
        spdlog::logger& logger = GetLogger();
        LogBuild(logger);

        Status prepare_status;
        if (!PrepareStandardState(__func__, "初期解の評価", logger, prepare_status)) {
            return false;
        }
        logger.info("初期解の評価を完了しました。(目的関数値: {})", GetObjectiveValue());
        return true;
    }

    /**
     * @brief モデルの整合性を検証する。
     *
     * 差分で進めた状態を、同じ解を全構築した独立の参照状態と突き合わせる。比べるのは全変数 (派生変数と目的変数を
     * 含む) と購読の辺である。変数の値は `raden::util::NearEqual` で丸め誤差を除いて比べる (浮動小数は optional・
     * 範囲・pair・tuple・構造体の中でも値の型の相対許容差で比べる)。打ち消し合う大きな項を出し入れして小さくなった
     * 和は、全構築から許容差を超えてずれ、不一致として報告される。初期伝播を反復の前に 1 度検証し、各反復で、棄却
     * した手の巻き戻しが直前の確定状態へ戻ること、受理した手を重ねた状態と操作履歴だけで追随した状態が全構築と一致
     * することを検証する。
     * @param iteration_limit 0 を指定すると Move ループを回さず、コンパイルと初期伝播だけを行う。
     * @return true: 実際に検証できた範囲すべてで不整合が検出されなかったこと。受理の手を作れない反復は
     *         スキップされるため、true は iteration_limit 回の網羅的検証を保証しない (実検証回数はログに出力する)。
     *         選出できる Move があり iteration_limit が 1 以上なら、true は受理の手まで検証した反復が 1 回以上
     *         あったことも保証する。選出できる Move が無いモデル (例: 全決定変数を固定した評価専用のモデル) と
     *         iteration_limit=0 では、コンパイルと初期解の検査だけを行い、全構築との突き合わせをせずに true
     *         を返しうる。
     *         false: 整合性チェックで不整合が検出された、初期解が不正、または選出できる Move があり
     *         iteration_limit が 1 以上なのに全ての反復がスキップされた (受理の手を 1 つも作れず、何も検証できな
     *         かった)。
     * @post モデルはコンパイル済みとなる (初期解が不正な場合を含む)。
     * @post 検証後の基準状態は初期解でも最適解でもない、最後に受理した手の後の状態となる。復元は行わない。
     *       iteration_limit=0 の場合のみ基準状態は初期解のまま。値の読み出し (GetValue) はこの基準状態を
     *       反映するため、意味のある解ではない。
     * @throws raden::util::Exception 変数が未登録、または
     *         変数の依存関係に循環がある場合。初期解の目的関数値が非有限 (NaN / ±Inf) の場合。変数の比較で非有限の
     *         浮動小数を見た場合。初期伝播後に呼ぶ処理 (AddInitialPropagationHook) が送出した場合 (透過。初期解が
     *         制約を満たすときだけ呼ぶ)。
     * @throws raden::util::Exception ノードの入力と出力に同じ変数がある場合、Move の伝播が同じ変数を書く追随ノード
     *         (Repair / Choice) へ届きうる場合、Move の Track / Peek の宣言と追随ノードの構成が食い違う場合、または
     *         変数の宣言種別 (決定 / 派生) と生産者が食い違う場合。
     * @throws raden::util::Exception (Debug 限定) 初期解か Move の手の後で、Move の契約 (`AddMoveContract`) が
     *         破れた場合。
     * @complexity O(iteration_limit) 回のイテレーション。各回で Move 2 回・Rollback・Plan リプレイ・
     *             全構築 1 回 (再取り込みの反復は 2 回)・全変数と購読の比較を行う。各 Move は最悪
     *             detail::kConsistencyCheckTrialLimit 回の試行で打ち切る。iteration_limit=0 では
     *             検証用の状態を作らない。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてからコンパイルし
     *       直す。検証は保存した初期値から始まる。
     */
    [[nodiscard]] bool ConsistencyCheck(const std::size_t iteration_limit = 1000) {
        spdlog::logger& logger = GetLogger();
        LogBuild(logger);

        logger.info("整合性チェックを開始します。(反復上限: {}, 試行上限: {})", iteration_limit,
                    detail::kConsistencyCheckTrialLimit);

        Status prepare_status;
        if (!PrepareStandardState(__func__, "整合性チェック", logger, prepare_status)) {
            return false;
        }

        if (iteration_limit == 0) {
            logger.info("反復上限が 0 のため、整合性チェックは初期伝播の検証のみで完了しました。");
            return true;
        }
        if (!std::as_const(model_definition_).GetNodeDefManager().HasSelectableMove()) {
            logger.info("選出できる Move が無いため、整合性チェックは初期伝播の検証のみで完了しました。");
            return true;
        }

        detail::ConsistencyVerifier verifier(model_definition_, *model_state_standard_, logger);
        return verifier.Run(iteration_limit);
    }

    /**
     * @brief モデル定義をコンパイルし求解を実行する。
     * @return 初期解が制約違反なら Status::InFeasible を返し求解はスキップする。選出できる Move が 1 つも無い
     *         (全決定変数を固定した評価専用のモデル) なら探索を行わず、初期解をそのまま最良解として Status::Optimal
     *         を返す。
     * @post 戻り値に関わらずモデルはコンパイル済みとなる。`GetSolveMetrics` は本呼び出しの結果を返す (探索した
     *       ならソルバーの記録、探索しなかったなら探索 0 回の値、初期解の違反で止まったなら送出)。
     * @throws raden::util::Exception 選出できる Move があるのにソルバーが未設定の場合。変数が未登録、
     *         変数の依存関係に循環がある場合。初期解の目的関数値が非有限
     *         (NaN / ±Inf) の場合。初期伝播後に呼ぶ処理
     *         (AddInitialPropagationHook。派生変数の候補集合と初期値の照合など) が送出した場合 (透過。初期解が
     *         制約を満たすときだけ呼ぶ)。
     * @throws raden::util::Exception ノードの入力と出力に同じ変数がある場合、Move の伝播が同じ変数を書く追随ノード
     *         (Repair / Choice) へ届きうる場合、Move の Track / Peek の宣言と追随ノードの構成が食い違う場合、または
     *         変数の宣言種別 (決定 / 派生) と生産者が食い違う場合。
     * @throws raden::util::Exception ソルバーの `Solve` が送出した場合 (透過)。
     * @throws std::system_error ソルバーの `Solve` がスレッドを作れない場合 (透過)。
     * @throws raden::util::Exception (Debug 限定) 初期解か Move の手の後で、Move の契約 (`AddMoveContract`) が
     *         破れた場合。
     * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてからコンパイルし
     *       直す。求解は保存した初期値から始まる。
     */
    Status Optimize() {
        spdlog::logger& logger = GetLogger();
        LogBuild(logger);
        if (RequiresProfiling()) {
            logger.warn("警告: プロファイリングが有効です。性能が低下します。");
        }

        metrics_source_ = MetricsSource::None;
        no_search_metrics_.reset();

        const auto prepare_start = std::chrono::steady_clock::now();
        Status prepare_status;
        if (!PrepareStandardState(__func__, "求解", logger, prepare_status)) {
            logger.info("状態: {}", StatusToString(prepare_status));
            return prepare_status;
        }
        LogModelSummary(logger,
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - prepare_start).count());

        if (!std::as_const(model_definition_).GetNodeDefManager().HasSelectableMove()) {
            logger.info("選出できる Move が無いため探索を行わず、初期解を最良解とします。");
            logger.info("状態: {}", StatusToString(Status::Optimal));
            RecordNoSearchMetrics();
            return Status::Optimal;
        }

        const Status status = Solve();
        metrics_source_ = MetricsSource::Solver;
        return status;
    }

   private:
    enum class MetricsSource : std::uint8_t {
        None,
        Solver,
        NoSearch,
    };

    void RecordNoSearchMetrics() {
        const double initial_objective = model_state_standard_->GetObjective().GetValue();
        SolveMetricsBase& metrics = no_search_metrics_.emplace();
        metrics.status = Status::Optimal;
        metrics.stop_reason = "選出できる Move が無いため探索しませんでした";
        metrics.initial_objective = initial_objective;
        metrics.best_objective = initial_objective;
        metrics.solve_stats = SolveStats{raden::util::IdVector<NodeId, NodeStats>(
            std::as_const(model_definition_).GetNodeDefManager().GetNodes().size())};
        metrics.trajectory_stats = {TrajectoryStats{.gen = 0, .solve_stats = metrics.solve_stats}};
        metrics_source_ = MetricsSource::NoSearch;
    }

    bool RequiresProfiling() const {
        for (const std::unique_ptr<SolveObserver>& observer : solve_observers_) {
            if (observer->RequiresProfiling()) {
                return true;
            }
        }
        return false;
    }

    static std::uint64_t MoveStreamSeedApartFromSolver(std::uint64_t solver_seed) noexcept {
        return raden::util::Mix64(solver_seed);
    }

    static void LogBuild(spdlog::logger& logger) { logger.info("{}", raden::DescribeBuild()); }

    void LogModelSummary(spdlog::logger& logger, double prepare_sec) const {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        const std::size_t var_count = var_def_manager.GetVarCount();
        std::size_t decision_count = 0;
        for (std::size_t i = 0; i < var_count; ++i) {
            if (var_def_manager.GetVarKind(VarId(i)) == VarKind::Decision) {
                ++decision_count;
            }
        }

        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        logger.info("モデル: 変数 {} (決定 {} / 派生 {})  ノード {}  辺 {}  前処理 {:.2f}s", var_count, decision_count,
                    var_count - decision_count, node_def_manager.GetNodes().size(), node_def_manager.GetEdgeCount(),
                    prepare_sec);
    }

    void DiscardCompiledModel(const std::string_view trigger) {
        const bool compiled = model_definition_.IsCompiled();
        const bool had_state = model_state_standard_ != nullptr;
        model_state_standard_.reset();
        model_definition_.DiscardCompiled();
        if (!compiled) return;
        if (had_state) {
            logger_->warn(
                "警告: コンパイル済みのモデルを破棄しました (契機: {})。求解の結果も破棄したため、再求解するまで "
                "GetValue は決定変数の初期値を返し、派生変数では送出します。",
                trigger);
        } else {
            logger_->warn("警告: コンパイル済みのモデルを破棄しました (契機: {})。", trigger);
        }
    }

    bool PrepareStandardState(const std::string_view trigger, std::string_view context_label, spdlog::logger& logger,
                              Status& status_out) {
        const EnvSettings& settings = env_.GetSettings();

        infeasibility_report_.reset();

        DiscardCompiledModel(trigger);
        model_definition_.Compile();

        model_state_standard_ = ModelState::Create(model_definition_, infeasibility_report_);
        if (!model_state_standard_) {
            logger.warn("警告: 初期解が制約を違反しているため、{}を開始できません。\n{}", context_label,
                        FormatInfeasibilityReport(*infeasibility_report_));
            status_out = Status::InFeasible;
            return false;
        }
        const double initial_objective = model_state_standard_->GetObjective().GetValue();
        if (!std::isfinite(initial_objective)) [[unlikely]] {
            throw raden::util::Exception("初期解の目的関数値が非有限 (NaN / ±Inf) です。value=" +
                                             std::to_string(initial_objective));
        }

        for (const InitialPropagationHook& hook : initial_hooks_) {
            hook(*this);
        }

        detail::WarnIfDependencyConcentrated(model_definition_, *model_state_standard_, logger);

        model_state_standard_->SetRandomSeed(MoveStreamSeedApartFromSolver(settings.GetInitialRandomSeed()));

        return true;
    }

    Status Solve() {
        if (!solver_) {
            throw raden::util::Exception("探索アルゴリズムが指定されていません。");
        }

        const EnvSettings& settings = env_.GetSettings();

        std::unique_ptr<SolveReportObserver> report_observer;
        if (settings.GetVerbosity() != Verbosity::Silent || !settings.GetLogFilePath().empty()) {
            report_observer = std::make_unique<SolveReportObserver>(*logger_);
        }

        std::vector<SolveObserver*> observers;
        observers.reserve(solve_observers_.size() + 1);
        if (report_observer) {
            observers.push_back(report_observer.get());
        }
        for (const std::unique_ptr<SolveObserver>& observer : solve_observers_) {
            observers.push_back(observer.get());
        }

        model_state_standard_->GetNodeRuntimeManager().SetProfiling(RequiresProfiling());

        solver_->SetRandomSeed(settings.GetInitialRandomSeed());
        solver_->SetSolveLogger(logger_);
        solver_->SetSolveObservers(observers);
        const Status status = solver_->Solve(model_definition_, *model_state_standard_);
        solver_->SetSolveObservers({});
        return status;
    }

    friend class ::raden::testing::TestAccessor;
    friend struct detail::PartitionVarEntry;
    friend struct detail::VarGroupEntry;
    friend struct detail::DefinitionValueAccess;
    friend struct detail::MoveOutputAccess;
    friend struct detail::DerivedKeyAccess;

    Env env_;
    ModelDefinition model_definition_;
    std::unique_ptr<ModelState> model_state_standard_;
    std::optional<InfeasibilityReport> infeasibility_report_;
    std::unique_ptr<SolverBase> solver_;
    MetricsSource metrics_source_ = MetricsSource::None;
    std::optional<SolveMetricsBase> no_search_metrics_;
    std::vector<InitialPropagationHook> initial_hooks_;
    std::uint64_t unique_key_serial_ = 0;
    std::vector<std::unique_ptr<SolveObserver>> solve_observers_;
    std::shared_ptr<spdlog::logger> logger_;
};

namespace detail {

struct DefinitionValueAccess {
    template <class T>
    static const T& Get(const Model& model, const Var<T> var) {
        model.model_definition_.CheckHandleModelId(var);
        return model.model_definition_.GetVarDefManager().GetInitialValue(var);
    }
    template <raden::util::StrongIdType Key>
    static std::optional<std::size_t> FindKeySpaceSize(const Model& model) {
        return model.model_definition_.FindKeySpaceSize<Key>();
    }
};

template <class ModelT, class T>
void CheckLiteralKeyRange(const ModelT& model, const T& value) {
    CheckValue(value,
               [&model]<raden::util::StrongIdType Key>(std::type_identity<Key>) {
                   return DefinitionValueAccess::FindKeySpaceSize<Key>(model);
               },
               CheckedValueKind::Literal, {});
}

struct MoveOutputAccess {
    template <class T>
    static const T& InitialValue(const Model& model, const Var<T> var) {
        model.model_definition_.CheckHandleModelId(var);
        model.ThrowIfDerivedOutputVar(NodeType::Move, var.GetVarId());
        return model.model_definition_.GetVarDefManager().GetInitialValue(var);
    }
};

}  // namespace detail

/**
 * @brief 式テンプレートから変数と不変量ノードを登録する。
 *
 * 同一の式を複数回渡すと同一の変数を返し、不変量ノードは 1 個だけ登録される。
 * 同一性は書かれた形の一致 (演算子・オペランドの並び順・定数値・入力変数) で判定する
 * ため、値として等価でも形が異なる式 (`a + b` と `b + a`、`(a + b) + c` と
 * `a + (b + c)`) は別の変数・別のノードになる。
 *
 * 式は書かれた形のまま構築され、代数的簡約は行わない。単位元・零元の除去 (`x + 0`、
 * `x * 1`、`x * 0`) も定数畳み込み (`2 + 3`) も行わないため、冗長な項は冗長なまま
 * ノードになる。
 * @return 名前は `expr` になる。
 * @throws raden::util::Exception 式が別モデル / 未初期化の変数を参照する場合、式のキーのリテラルが宣言済みの
 *         キー空間の範囲外の場合 (登録時。Release でも)。
 * @note コンパイル済みなら、コンパイル済みの状態 (コンパイルの産物と基準状態) を捨て、警告を書いてから受理する。
 */
template <class Expr>
    requires ScalarExpr<std::remove_cvref_t<Expr>>
Var<typename std::remove_cvref_t<Expr>::value_type> ToVar(Model& model, const Expr& expr) {
    using ResultT = typename std::remove_cvref_t<Expr>::value_type;
    const auto in = detail::InternInputs(model, In(expr));
    const Var<ResultT> output_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<ResultT>(
        model, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("expr"), in));
    model.GetOrAddInvariant(
        detail::LibraryLabel("expr"), in, Out(output_var), Work(),
        [](VarAccessor& var_accessor, PropagationMode, const auto& inputs, const auto& output_refs, const auto&) {
            const auto& [expr_ref] = inputs;
            auto& [output_ref] = output_refs;
            var_accessor.SetValue(output_ref, var_accessor.GetValue(expr_ref));
        });
    return output_var;
}

}  // namespace cbls
}  // namespace raden

#endif  // RADEN_CBLS_MODEL_H
