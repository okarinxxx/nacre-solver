#ifndef RADEN_CBLS_DETAIL_DERIVED_KEY_ACCESS_H
#define RADEN_CBLS_DETAIL_DERIVED_KEY_ACCESS_H

#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/label.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_adapter.h"

namespace raden::cbls::detail {

struct DerivedKeyAccess {
    template <class ModelT, class... InputVar, class... Params>
    static InvariantKey MakeKey(ModelT& model, const Label label, const InSpec<InputVar...>& input_vars,
                                const Params&... params) {
        return model.MakeKey(label, input_vars, params...);
    }
    template <class ModelT, class... InputVar>
    static InvariantKey MakeUniqueKey(ModelT& model, const Label label, const InSpec<InputVar...>& input_vars) {
        return model.MakeUniqueKey(label, input_vars);
    }
    template <class T, class ModelT>
    static Var<T> AddDerivedVar(ModelT& model, const InvariantKey& key) {
        return model.template AddDerivedVar<T>(key);
    }
    template <class T, class ModelT>
    static Var<T> GetOrAddDerivedVar(ModelT& model, const InvariantKey& key) {
        return model.template GetOrAddDerivedVar<T>(key);
    }
    template <class T, class ModelT>
    static bool HasVar(const ModelT& model, const InvariantKey& key) {
        return model.template HasVar<T>(key);
    }
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_DERIVED_KEY_ACCESS_H
