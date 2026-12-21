#include "fixint.hpp"

int main() {
    vulfixint::Int<1> value(0);
    unsigned index = 0;
    value.pick<1>(index) = vulfixint::Int<1>(1);
    const auto& bits = value;
    return vulfixint::Int<1>(bits.pick<1>(index)).to<unsigned>() == 1 ? 0 : 1;
}
