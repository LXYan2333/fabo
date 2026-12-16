"""The direct x guard must protect every incremental exponent subtraction."""
from fractions import Fraction
import json
import subprocess

import pytest

from workflow.additive.tests.test_simd_portability import INCLUDE, compile_source
from workflow.additive.tests.simd_support import require_host_isa


def test_normalized_lower_bound():
    # A_n is decreasing in u; A_{n+1}(4)/A_n(4) = (2n+1)/8.
    # Lower-bound sqrt(pi) by 1.5 in A_4(4) = 105 sqrt(pi) / 16384.
    minimum = Fraction(105 * 3, 2 * 16384)
    assert minimum > Fraction(1, 128)
    # Account for coefficient, reciprocal, h/j and Horner rounding.
    # The displacement is exact by Sterbenz. Bound each monomial by
    # expanding the rounded nested FMAs: <= 3p + 3 rounding factors.
    eps = Fraction(1, 2**53)
    models = json.loads((INCLUDE/'manifest.json').read_text())['models']
    for entry in models.values():
        record = entry['record']
        b = record['tail']['retained_bits']
        high = record['tail']['storage']['highest_reference_order']
        degree = max(record['degrees'])
        assert b >= 9 and high <= 31 and degree <= 7
        ratio = Fraction(2*high-1, 2 << b)
        assert ratio < Fraction(1, 16)
        rounding = (1+eps)**(3*degree+3)
        # nextUp cannot reduce the constant. The correction is at most
        # 1.5 ulps of the rounded coefficient (at most 3 eps relative).
        lower = minimum * ((1-eps)**2 - rounding*(ratio/(1-ratio) + 3*eps))
        assert lower > Fraction(1, 256)


@pytest.mark.parametrize('flags', [
    ['-DHWY_COMPILE_ONLY_SCALAR'],
    ['-DHWY_COMPILE_ONLY_STATIC', '-march=haswell', '-maes'],
    ['-DHWY_COMPILE_ONLY_STATIC', '-march=icelake-server'],
])
def test_incremental_scale_powers(tmp_path, flags):
    require_host_isa(flags, execute=True)
    source = r'''
#include "fast_boys/selected_simd.h"
namespace hn=hwy::HWY_NAMESPACE;
namespace fb=fast_boys::simd::HWY_NAMESPACE;
using Op=fb::detail::Ops<fb::D>;
template<int Last> bool check() {
 static_assert(fast_boys::detail::SatisfiesNormalBoundAssumptions<fast_boys::selected::Model<Last>>());
 if constexpr (Last > 0) {
   const double limit=std::ldexp(1.,2*(1014/(2*Last+1)+1));
   if(!Op::AllNormal<Last>(Op::S(std::nextafter(limit,0.))) ||
       Op::AllNormal<Last>(Op::S(limit)) ||
       Op::AllNormal<Last>(Op::S(std::nextafter(limit,INFINITY)))) return false;
 }
 for(unsigned k=0; k<=511; ++k) {
   const bool safe=(2*Last+1)*k<=1014;
   for(double u:{1.,std::nextafter(4.,0.)}) {
     const double x=std::ldexp(u,2*k);
     if(Op::AllNormal<Last>(Op::S(x))!=safe) return false;
   }
   auto power=safe ? Op::ScaleUnit<true>(Op::SU(k)) : Op::ScaleUnit<false>(Op::SU(k));
   const auto absolute=Op::ScaleMultiple<2*Last+1>(power);
   const auto step=hn::Add(power,power);
   for(unsigned n=0; n<=Last; ++n) {
     const std::uint64_t p=(2*n+1)*k;
     if(hn::GetLane(power)!=(safe ? p<<52 : p)) return false;
     if(n==Last && hn::GetLane(power)!=hn::GetLane(absolute)) return false;
     if(n<Last) power=Op::AdvanceScale(power,step);
   }
 }
 if constexpr (Last>0) return check<Last-1>();
 return true;
}
int main() { return !check<24>(); }
'''
    exe = compile_source(tmp_path, source, flags=flags, link=True)
    subprocess.run([exe], check=True)
