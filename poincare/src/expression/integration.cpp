#include "integration.h"

#include <poincare/k_tree.h>
#include <poincare/src/memory/n_ary.h>
#include <poincare/src/memory/pattern_matching.h>

#include "advanced_reduction.h"
#include "dependency.h"
#include "integer.h"
#include "parametric.h"
#include "poincare/src/expression/k_tree.h"
#include "properties.h"
#include "systematic_reduction.h"
#include "variables.h"

namespace Poincare::Internal {

/* Exact integration of the usual families of integrands, built on closed forms
 * of antiderivatives:
 * - powers: (c*x+d)^p, 1/(c*x+d), ln(c*x+d)
 * - exponentials: e^(c*x+d) (and thus k^x)
 * - x^n*e^(c*x+d), x^n*sin(c*x+d) and x^n*cos(c*x+d)
 * - e^(p*x+d)*sin(q*x+e) and e^(p*x+d)*cos(q*x+e)
 * - sin(c*x+d)^2 and cos(c*x+d)^2
 * - 1/(x^2+k)
 * Every function returns nullptr when its form or its validity conditions
 * (signs of the bounds, non-null coefficients...) are not met, in which case
 * the integral is left as is. */

constexpr static int k_maxMonomialDegree = 8;

// Real number that is strictly positive
static bool IsStrictlyPositiveReal(const Tree* e) {
  ComplexProperties p = GetComplexProperties(e);
  return p.isReal() && p.realSign().isStrictlyPositive();
}

static bool IsStrictlyNegativeReal(const Tree* e) {
  ComplexProperties p = GetComplexProperties(e);
  return p.isReal() && p.realSign().isStrictlyNegative();
}

static bool IsNonNegativeReal(const Tree* e) {
  ComplexProperties p = GetComplexProperties(e);
  return p.isReal() && p.realSign().isPositive();
}

static bool IsNonNull(const Tree* e) {
  return !GetComplexProperties(e).canBeNull();
}

static bool IsNonNullReal(const Tree* e) {
  ComplexProperties p = GetComplexProperties(e);
  return p.isReal() && !p.canBeNull();
}

/* Try to write [e] as c*x+d, with x the local variable and c, d independent of
 * x. On success, c and d are pushed on the tree stack, out of the scope of the
 * integral. */
static bool MatchAffine(const Tree* e, TreeRef* c, TreeRef* d) {
  TreeRef offset = SharedTreeStack->pushAdd(0);
  const Tree* linear = nullptr;
  bool success = true;
  if (e->isAdd()) {
    for (const Tree* child : e->children()) {
      if (Variables::CanEnterOrLeaveScope(child)) {
        NAry::AddChild(offset, child->cloneTree());
      } else if (!linear) {
        linear = child;
      } else {
        success = false;
        break;
      }
    }
  } else if (Variables::CanEnterOrLeaveScope(e)) {
    success = false;
  } else {
    linear = e;
  }
  if (!success || !linear) {
    offset->removeTree();
    return false;
  }
  TreeRef coefficient = SharedTreeStack->pushMult(0);
  if (Variables::IsVariableWithId(linear, Parametric::k_localVariableId)) {
    NAry::AddChild(coefficient, SharedTreeStack->pushOne());
  } else if (linear->isMult()) {
    int numberOfVariables = 0;
    for (const Tree* child : linear->children()) {
      if (Variables::IsVariableWithId(child, Parametric::k_localVariableId)) {
        numberOfVariables++;
      } else if (Variables::CanEnterOrLeaveScope(child)) {
        NAry::AddChild(coefficient, child->cloneTree());
      } else {
        numberOfVariables = -1;
        break;
      }
    }
    if (numberOfVariables != 1) {
      coefficient->removeTree();
      offset->removeTree();
      return false;
    }
  } else {
    coefficient->removeTree();
    offset->removeTree();
    return false;
  }
  SystematicReduction::ShallowReduce(coefficient);
  SystematicReduction::ShallowReduce(offset);
  Variables::LeaveScope(coefficient);
  Variables::LeaveScope(offset);
  *c = coefficient;
  *d = offset;
  return true;
}

// Return c*a+d reduced
static Tree* AffineAt(const Tree* c, const Tree* d, const Tree* x) {
  return PatternMatching::CreateReduce(KAdd(KMult(KA, KB), KC),
                                       {.KA = c, .KB = x, .KC = d});
}

// Return (F(b)-F(a))/c reduced, with F(x) = [antiderivativeAt](c*x+d).
template <typename Antiderivative>
static Tree* DifferenceOverCoefficient(const Tree* c, const Tree* d,
                                       const Tree* a, const Tree* b,
                                       Antiderivative antiderivativeAt) {
  TreeRef ua = AffineAt(c, d, a);
  TreeRef ub = AffineAt(c, d, b);
  TreeRef fa = antiderivativeAt(ua);
  TreeRef fb = antiderivativeAt(ub);
  TreeRef result = PatternMatching::CreateReduce(
      KMult(KPow(KA, -1_e), KAdd(KB, KMult(-1_e, KC))),
      {.KA = c, .KB = fb, .KC = fa});
  fb->removeTree();
  fa->removeTree();
  ub->removeTree();
  ua->removeTree();
  return result;
}

// int((c*x+d)^p, x, a, b) with p rational
static Tree* IntegratePower(const Tree* base, const Tree* exponent,
                            const Tree* a, const Tree* b,
                            bool baseMustBePositive = false) {
  if (!exponent->isRational() ||
      !Variables::CanEnterOrLeaveScope(exponent)) {
    return nullptr;
  }
  TreeRef c, d;
  if (!MatchAffine(base, &c, &d)) {
      return nullptr;
  }
  TreeRef result;
  if (IsNonNullReal(c)) {
    TreeRef ua = AffineAt(c, d, a);
    TreeRef ub = AffineAt(c, d, b);
    if (baseMustBePositive &&
        !(IsStrictlyPositiveReal(ua) && IsStrictlyPositiveReal(ub))) {
      ub->removeTree();
      ua->removeTree();
      d->removeTree();
      c->removeTree();
      return nullptr;
    }
    bool sameStrictSign = (IsStrictlyPositiveReal(ua) &&
                           IsStrictlyPositiveReal(ub)) ||
                          (IsStrictlyNegativeReal(ua) &&
                           IsStrictlyNegativeReal(ub));
    if (exponent->isMinusOne()) {
      // int(1/u, x, a, b) = (ln|u(b)|-ln|u(a)|)/c
      if (sameStrictSign) {
        result = PatternMatching::CreateReduce(
            KMult(KPow(KA, -1_e),
                  KAdd(KLn(KAbs(KB)), KMult(-1_e, KLn(KAbs(KC))))),
            {.KA = c, .KB = ub, .KC = ua});
      }
    } else {
      bool valid;
      if (exponent->isInteger()) {
        valid = exponent->isPositiveInteger() || sameStrictSign;
      } else if (exponent->isStrictlyNegativeRational()) {
        // Singular at 0
        valid = IsStrictlyPositiveReal(ua) && IsStrictlyPositiveReal(ub);
      } else {
        valid = IsNonNegativeReal(ua) && IsNonNegativeReal(ub);
      }
      if (valid) {
        // int(u^p, x, a, b) = (u(b)^(p+1)-u(a)^(p+1))/(c*(p+1))
        result = PatternMatching::CreateReduce(
            KMult(KPow(KMult(KA, KAdd(KD, 1_e)), -1_e),
                  KAdd(KPow(KB, KAdd(KD, 1_e)),
                       KMult(-1_e, KPow(KC, KAdd(KD, 1_e))))),
            {.KA = c, .KB = ub, .KC = ua, .KD = exponent});
      }
    }
    ub->removeTree();
    ua->removeTree();
  }
  d->removeTree();
  c->removeTree();
  return result;
}

// int(e^(c*x+d), x, a, b)
static Tree* IntegrateExp(const Tree* argument, const Tree* a, const Tree* b) {
  TreeRef c, d;
  if (!MatchAffine(argument, &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNull(c)) {
    // int(e^u, x, a, b) = (e^u(b)-e^u(a))/c
    result = DifferenceOverCoefficient(c, d, a, b, [](const Tree* u) {
      return PatternMatching::CreateReduce(KExp(KA), {.KA = u});
    });
  }
  d->removeTree();
  c->removeTree();
  return result;
}

// int(ln(c*x+d), x, a, b) with c*a+d and c*b+d strictly positive
static Tree* IntegrateLn(const Tree* argument, const Tree* a, const Tree* b) {
  TreeRef c, d;
  if (!MatchAffine(argument, &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNullReal(c)) {
    TreeRef ua = AffineAt(c, d, a);
    TreeRef ub = AffineAt(c, d, b);
    /* u may be null on a bound: the integral is improper but convergent since
     * u*ln(u)-u tends to 0 when u tends to 0. */
    bool valid = (IsStrictlyPositiveReal(ua) || ua->isZero()) &&
                 (IsStrictlyPositiveReal(ub) || ub->isZero()) &&
                 !(ua->isZero() && ub->isZero());
    ub->removeTree();
    ua->removeTree();
    if (valid) {
      // int(ln(u), x, a, b) = (u(b)*ln(u(b))-u(b)-(u(a)*ln(u(a))-u(a)))/c
      result = DifferenceOverCoefficient(c, d, a, b, [](const Tree* u) {
        if (u->isZero()) {
          return (0_e)->cloneTree();
        }
        return PatternMatching::CreateReduce(
            KAdd(KMult(KA, KLn(KA)), KMult(-1_e, KA)), {.KA = u});
      });
    }
  }
  d->removeTree();
  c->removeTree();
  return result;
}

// int(sin(c*x+d)^2, x, a, b) and int(cos(c*x+d)^2, x, a, b)
static Tree* IntegrateSquaredTrig(const Tree* trig, const Tree* a,
                                  const Tree* b) {
  assert(trig->isTrig());
  TreeRef c, d;
  if (!MatchAffine(trig->child(0), &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNull(c)) {
    // sin^2(u) = (1-cos(2u))/2 and cos^2(u) = (1+cos(2u))/2
    bool isSin = trig->child(1)->isOne();
    TreeRef ua = AffineAt(c, d, a);
    TreeRef ub = AffineAt(c, d, b);
    // (b-a)/2 -+ (sin(2u(b))-sin(2u(a)))/(4c)
    result = PatternMatching::CreateReduce(
        KAdd(KMult(1_e / 2_e, KAdd(KA, KMult(-1_e, KB))),
             KMult(KD, KPow(KMult(4_e, KC), -1_e),
                   KAdd(KTrig(KMult(2_e, KE), 1_e),
                        KMult(-1_e, KTrig(KMult(2_e, KF), 1_e))))),
        {.KA = b,
         .KB = a,
         .KC = c,
         .KD = isSin ? -1_e : 1_e,
         .KE = ub,
         .KF = ua});
    ub->removeTree();
    ua->removeTree();
  }
  d->removeTree();
  c->removeTree();
  return result;
}

// int(1/(x^2+k), x, a, b) with k a strictly positive real constant
static Tree* IntegrateInverseSquarePlusConstant(const Tree* base,
                                                const Tree* a,
                                                const Tree* b) {
  if (!base->isAdd() || base->numberOfChildren() != 2) {
    return nullptr;
  }
  const Tree* square = nullptr;
  const Tree* constant = nullptr;
  for (const Tree* child : base->children()) {
    if (child->isPow() &&
        Variables::IsVariableWithId(child->child(0),
                                    Parametric::k_localVariableId) &&
        child->child(1)->isTwo()) {
      square = child;
    } else if (Variables::CanEnterOrLeaveScope(child)) {
      constant = child;
    }
  }
  if (!square || !constant) {
    return nullptr;
  }
  TreeRef k = constant->cloneTree();
  Variables::LeaveScope(k);
  TreeRef result;
  if (IsStrictlyPositiveReal(k)) {
    // int(1/(x^2+k), x, a, b) = (atan(b/√k)-atan(a/√k))/√k
    result = PatternMatching::CreateReduce(
        KMult(KPow(KA, -1_e / 2_e),
              KAdd(KATanRad(KMult(KB, KPow(KA, -1_e / 2_e))),
                   KMult(-1_e, KATanRad(KMult(KC, KPow(KA, -1_e / 2_e)))))),
        {.KA = k, .KB = b, .KC = a});
  }
  k->removeTree();
  return result;
}

/* int(x^n*e^(c*x+d), x, a, b) with n a positive integer:
 * x^n*e^(cx) has the antiderivative
 * e^(cx)*sum((-1)^k*n!/(n-k)!*x^(n-k)/c^(k+1), k, 0, n) */
static Tree* IntegrateMonomialTimesExp(int n, const Tree* argument,
                                       const Tree* a, const Tree* b) {
  TreeRef c, d;
  if (!MatchAffine(argument, &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNull(c)) {
    TreeRef sum = SharedTreeStack->pushZero();
    int coefficient = 1;  // (-1)^k*n!/(n-k)!
    for (int k = 0; k <= n; k++) {
      if (k > 0) {
        coefficient *= -(n - k + 1);
      }
      TreeRef coefficientTree = SharedTreeStack->pushInteger(coefficient);
      TreeRef cPower = SharedTreeStack->pushInteger(-(k + 1));
      TreeRef xPower = SharedTreeStack->pushInteger(n - k);
      // coefficient*c^-(k+1)*(b^(n-k)*e^(cb+d)-a^(n-k)*e^(ca+d))
      TreeRef term =
          k == n
              // 0^0 is undefined: do not write x^0
              ? PatternMatching::CreateReduce(
                    KMult(KA, KPow(KB, KC),
                          KAdd(KExp(KAdd(KMult(KB, KD), KF)),
                               KMult(-1_e, KExp(KAdd(KMult(KB, KG), KF))))),
                    {.KA = coefficientTree,
                     .KB = c,
                     .KC = cPower,
                     .KD = b,
                     .KF = d,
                     .KG = a})
              : PatternMatching::CreateReduce(
                    KMult(KA, KPow(KB, KC),
                          KAdd(KMult(KPow(KD, KE),
                                     KExp(KAdd(KMult(KB, KD), KF))),
                               KMult(-1_e, KPow(KG, KE),
                                     KExp(KAdd(KMult(KB, KG), KF))))),
                    {.KA = coefficientTree,
                     .KB = c,
                     .KC = cPower,
                     .KD = b,
                     .KE = xPower,
                     .KF = d,
                     .KG = a});
      TreeRef newSum = PatternMatching::CreateReduce(KAdd(KA, KB),
                                                     {.KA = sum, .KB = term});
      term->removeTree();
      xPower->removeTree();
      cPower->removeTree();
      coefficientTree->removeTree();
      sum->removeTree();
      sum = newSum;
    }
    result = sum;
  }
  d->removeTree();
  c->removeTree();
  return result;
}

/* int(x^n*sin(c*x+d), x, a, b) and int(x^n*cos(c*x+d), x, a, b):
 *   S_n = [-x^n*cos(c*x+d)/c]_a^b + n/c*C_(n-1)
 *   C_n = [x^n*sin(c*x+d)/c]_a^b - n/c*S_(n-1) */
static Tree* MonomialTimesTrigValue(int n, bool isSin, const Tree* c,
                                    const Tree* d, const Tree* a,
                                    const Tree* b) {
  TreeRef nTree = SharedTreeStack->pushInteger(n);
  TreeRef ua = AffineAt(c, d, a);
  TreeRef ub = AffineAt(c, d, b);
  /* Boundary term:
   * sin: -(b^n*cos(u(b))-a^n*cos(u(a)))/c
   * cos: (b^n*sin(u(b))-a^n*sin(u(a)))/c */
  TreeRef boundary =
      n == 0
          // 0^0 is undefined: do not write x^0
          ? PatternMatching::CreateReduce(
                KMult(KE, KPow(KA, -1_e),
                      KAdd(KTrig(KC, KF), KMult(-1_e, KTrig(KH, KF)))),
                {.KA = c,
                 .KC = ub,
                 .KE = isSin ? -1_e : 1_e,
                 .KF = isSin ? 0_e : 1_e,
                 .KH = ua})
          : PatternMatching::CreateReduce(
                KMult(KE, KPow(KA, -1_e),
                      KAdd(KMult(KPow(KB, KD), KTrig(KC, KF)),
                           KMult(-1_e, KPow(KG, KD), KTrig(KH, KF)))),
                {.KA = c,
                 .KB = b,
                 .KC = ub,
                 .KD = nTree,
                 .KE = isSin ? -1_e : 1_e,
                 .KF = isSin ? 0_e : 1_e,
                 .KG = a,
                 .KH = ua});
  TreeRef result = boundary;
  if (n > 0) {
    TreeRef lower = MonomialTimesTrigValue(n - 1, !isSin, c, d, a, b);
    // sin: +n/c*C_(n-1), cos: -n/c*S_(n-1)
    TreeRef correction = PatternMatching::CreateReduce(
        KMult(KA, KB, KPow(KC, -1_e), KD),
        {.KA = isSin ? 1_e : -1_e, .KB = nTree, .KC = c, .KD = lower});
    result = PatternMatching::CreateReduce(KAdd(KA, KB),
                                           {.KA = boundary, .KB = correction});
    correction->removeTree();
    lower->removeTree();
    boundary->removeTree();
  }
  ub->removeTree();
  ua->removeTree();
  nTree->removeTree();
  return result;
}

static Tree* IntegrateMonomialTimesTrig(int n, const Tree* trig,
                                        const Tree* a, const Tree* b) {
  TreeRef c, d;
  if (!MatchAffine(trig->child(0), &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNull(c)) {
    result = MonomialTimesTrigValue(n, trig->child(1)->isOne(), c, d, a, b);
  }
  d->removeTree();
  c->removeTree();
  return result;
}

/* int(e^(p*x+d)*sin(q*x+f), x, a, b) and int(e^(p*x+d)*cos(q*x+f), x, a, b):
 *  e^(px)*sin(qx+f) has the antiderivative e^(px)*(p*sin(qx+f)-q*cos(qx+f))/(p^2+q^2)
 *  e^(px)*cos(qx+f) has the antiderivative e^(px)*(p*cos(qx+f)+q*sin(qx+f))/(p^2+q^2) */
static Tree* IntegrateExpTimesTrig(const Tree* exp, const Tree* trig,
                                   const Tree* a, const Tree* b) {
  TreeRef p, d;
  if (!MatchAffine(exp->child(0), &p, &d)) {
    return nullptr;
  }
  TreeRef q, f;
  if (!MatchAffine(trig->child(0), &q, &f)) {
    d->removeTree();
    p->removeTree();
    return nullptr;
  }
  TreeRef result;
  // p^2+q^2 must not be null
  if (GetComplexProperties(p).isReal() && GetComplexProperties(q).isReal() &&
      (IsNonNull(p) || IsNonNull(q))) {
    bool isSin = trig->child(1)->isOne();
    // G(x) = e^(px+d)*(p*S-q*C)/(p^2+q^2) for sin, (p*C+q*S)/(p^2+q^2) for cos
    TreeRef ga, gb;
    for (int i = 0; i < 2; i++) {
      const Tree* x = i == 0 ? b : a;
      TreeRef ux = AffineAt(p, d, x);
      TreeRef vx = AffineAt(q, f, x);
      TreeRef g = PatternMatching::CreateReduce(
          KMult(KExp(KA),
                KAdd(KMult(KB, KTrig(KC, KD)), KMult(KE, KG, KTrig(KC, KF))),
                KPow(KAdd(KPow(KB, 2_e), KPow(KG, 2_e)), -1_e)),
          {.KA = ux,
           .KB = p,
           .KC = vx,
           .KD = isSin ? 1_e : 0_e,
           .KE = isSin ? -1_e : 1_e,
           .KF = isSin ? 0_e : 1_e,
           .KG = q});
      vx->removeTree();
      ux->removeTree();
      (i == 0 ? gb : ga) = g;
    }
    result = PatternMatching::CreateReduce(KAdd(KA, KMult(-1_e, KB)),
                                           {.KA = gb, .KB = ga});
    ga->removeTree();
    gb->removeTree();
  }
  f->removeTree();
  q->removeTree();
  d->removeTree();
  p->removeTree();
  return result;
}

// int(sin(c*x+d), x, a, b) and int(cos(c*x+d), x, a, b)
static Tree* IntegrateTrig(const Tree* trig, const Tree* a, const Tree* b) {
  assert(trig->isTrig());
  TreeRef c, d;
  if (!MatchAffine(trig->child(0), &c, &d)) {
    return nullptr;
  }
  TreeRef result;
  if (IsNonNull(c)) {
    bool isSin = trig->child(1)->isOne();
    // int(sin(u), x, a, b) = (-cos(u(b))+cos(u(a)))/c
    // int(cos(u), x, a, b) = (sin(u(b))-sin(u(a)))/c
    result = DifferenceOverCoefficient(c, d, a, b, [isSin](const Tree* u) {
      return PatternMatching::CreateReduce(
          KMult(KB, KTrig(KA, KC)),
          {.KA = u, .KB = isSin ? -1_e : 1_e, .KC = isSin ? 0_e : 1_e});
    });
  }
  d->removeTree();
  c->removeTree();
  return result;
}

// Return true if e is x^n with n a positive integer not greater than the max.
static bool MatchMonomial(const Tree* e, int* degree) {
  if (Variables::IsVariableWithId(e, Parametric::k_localVariableId)) {
    *degree = 1;
    return true;
  }
  if (e->isPow() &&
      Variables::IsVariableWithId(e->child(0), Parametric::k_localVariableId) &&
      Integer::Is<uint8_t>(e->child(1)) && e->child(1)->isPositiveInteger()) {
    *degree = Integer::Handler(e->child(1)).to<uint8_t>();
    return *degree <= k_maxMonomialDegree;
  }
  return false;
}

/* int(e^u/(k+e^u), x, a, b) with u=c*x+d and k a strictly positive real
 * constant: the antiderivative is ln(k+e^u)/c */
static Tree* IntegrateExpOverKPlusExp(const Tree* exp, const Tree* denominator,
                                      const Tree* a, const Tree* b) {
  if (!denominator->isPow() || !denominator->child(1)->isMinusOne() ||
      !denominator->child(0)->isAdd() ||
      denominator->child(0)->numberOfChildren() != 2) {
    return nullptr;
  }
  const Tree* sum = denominator->child(0);
  const Tree* constant = sum->child(0);
  const Tree* otherExp = constant->nextTree();
  if (!Variables::CanEnterOrLeaveScope(constant)) {
    return nullptr;
  }
  if (!otherExp->treeIsIdenticalTo(exp)) {
    return nullptr;
  }
  TreeRef k = constant->cloneTree();
  Variables::LeaveScope(k);
  TreeRef c, d;
  TreeRef result;
  if (IsStrictlyPositiveReal(k) && MatchAffine(exp->child(0), &c, &d)) {
    if (IsNonNull(c)) {
      TreeRef kValue = k;
      result = DifferenceOverCoefficient(
          c, d, a, b, [kValue](const Tree* u) {
            return PatternMatching::CreateReduce(KLn(KAdd(KA, KExp(KB))),
                                                 {.KA = kValue, .KB = u});
          });
    }
    d->removeTree();
    c->removeTree();
  }
  k->removeTree();
  return result;
}

// int(f(x)*g(x), x, a, b) for the products listed at the top of the file
static Tree* IntegrateProduct(const Tree* product, const Tree* a,
                              const Tree* b) {
  if (product->numberOfChildren() != 2) {
    return nullptr;
  }
  const Tree* first = product->child(0);
  const Tree* second = first->nextTree();
  for (int i = 0; i < 2; i++) {
    const Tree* monomial = i == 0 ? first : second;
    const Tree* other = i == 0 ? second : first;
    int n;
    if (MatchMonomial(monomial, &n)) {
      if (other->isExp()) {
        return IntegrateMonomialTimesExp(n, other->child(0), a, b);
      }
      if (other->isTrig()) {
        return IntegrateMonomialTimesTrig(n, other, a, b);
      }
    }
  }
  if (first->isExp() && second->isPow()) {
    if (Tree* result = IntegrateExpOverKPlusExp(first, second, a, b)) {
      return result;
    }
  }
  if (second->isExp() && first->isPow()) {
    if (Tree* result = IntegrateExpOverKPlusExp(second, first, a, b)) {
      return result;
    }
  }
  if (first->isExp() && second->isTrig()) {
    return IntegrateExpTimesTrig(first, second, a, b);
  }
  if (first->isTrig() && second->isExp()) {
    return IntegrateExpTimesTrig(second, first, a, b);
  }
  return nullptr;
}

/* Over an interval where the local variable x is strictly positive, or
 * non-negative if [includesZero], return true if [e] is strictly positive (or
 * non-negative if [strict] is false) at every point. It is conservative.
 * For instance x, √(x) or 2*x+1 are strictly positive if x > 0. */
static bool IsPositiveOnInterval(const Tree* e, bool includesZero,
                                 bool strict) {
  if (Variables::IsVariableWithId(e, Parametric::k_localVariableId)) {
    return !(strict && includesZero);
  }
  if (Variables::CanEnterOrLeaveScope(e)) {
    TreeRef constant = e->cloneTree();
    Variables::LeaveScope(constant);
    bool result =
        strict ? IsStrictlyPositiveReal(constant) : IsNonNegativeReal(constant);
    constant->removeTree();
    return result;
  }
  if ((e->isPow() || e->isPowReal()) &&
      Variables::CanEnterOrLeaveScope(e->child(1))) {
    return IsPositiveOnInterval(e->child(0), includesZero, strict);
  }
  if (e->isMult()) {
    for (const Tree* child : e->children()) {
      if (!IsPositiveOnInterval(child, includesZero, strict)) {
        return false;
      }
    }
    return true;
  }
  if (e->isAdd()) {
    bool oneStrict = false;
    for (const Tree* child : e->children()) {
      if (!IsPositiveOnInterval(child, includesZero, false)) {
        return false;
      }
      oneStrict = oneStrict || IsPositiveOnInterval(child, includesZero, true);
    }
    return !strict || oneStrict;
  }
  return false;
}

static Tree* Integrate(const Tree* symbol, const Tree* a, const Tree* b,
                       const Tree* integrand, bool force) {
  if (Variables::CanEnterOrLeaveScope(integrand)) {
    // int(c, x, a, b) = c*(b-a) if c does not depend on x
    Tree* result = integrand->cloneTree();
    Variables::LeaveScope(result);
    result->moveTreeOverTree(
        PatternMatching::CreateReduce(KMult(KC, KAdd(KB, KMult(-1_e, KA))),
                                      {.KA = a, .KB = b, .KC = result}));
    return result;
  }
  switch (integrand->type()) {
    case Type::Add: {
      Tree* result = SharedTreeStack->pushAdd(integrand->numberOfChildren());
      for (const Tree* child : integrand->children()) {
        Integrate(symbol, a, b, child, true);
      }
      SystematicReduction::ShallowReduce(result);
      return result;
    }
    case Type::Mult: {
      // Separate the constant part of the integrand
      TreeRef constant = SharedTreeStack->pushMult(0);
      TreeRef remainingIntegrand = SharedTreeStack->pushMult(0);
      for (const Tree* child : integrand->children()) {
        NAry::AddChild(Variables::CanEnterOrLeaveScope(child)
                           ? constant
                           : remainingIntegrand,
                       child->cloneTree());
      }
      if (constant->numberOfChildren() > 0) {
        assert(remainingIntegrand->numberOfChildren() > 0);
        assert(constant->nextTree() == remainingIntegrand);
        // int(c * f(x), x, a, b) = c * int(f(x), x, a, b)
        Variables::LeaveScope(constant);
        NAry::SquashIfUnary(remainingIntegrand);
        COSTLY_ASSERT(!SystematicReduction::ShallowReduce(remainingIntegrand));
        remainingIntegrand->moveTreeOverTree(
            Integrate(symbol, a, b, remainingIntegrand, true));
        NAry::SetNumberOfChildren(constant, constant->numberOfChildren() + 1);
        SystematicReduction::ShallowReduce(constant);
        return constant;
      }
      // No constant part
      remainingIntegrand->removeTree();
      constant->removeTree();
      if (Tree* result = IntegrateProduct(integrand, a, b)) {
        return result;
      }
      break;
    }
    case Type::Var: {
      // Case of other variable has been escaped earlier
      assert(Variables::Id(integrand) == 0);
      // int(x, x, a, b) = 1/2 * (b^2 - a^2)
      return PatternMatching::CreateReduce(
          KMult(1_e / 2_e, KAdd(KPow(KB, 2_e), KMult(-1_e, KPow(KA, 2_e)))),
          {.KA = a, .KB = b});
    }
    case Type::Dep: {
      /* int(dep(f(x), {...}), x, a, b) = int(f(x), x, a, b) if the dependencies
       * hold on the whole interval, i.e. they are nonNull(x) or realPos(x)
       * and the bounds are real with the same strict sign. Dependencies may
       * only fail on a bound (improper integral): each integration rule is
       * responsible for checking that the integral converges. */
      const Tree* deps = integrand->child(1);
      bool bothPositive =
          IsStrictlyPositiveReal(a) && IsStrictlyPositiveReal(b);
      bool bothNegative =
          IsStrictlyNegativeReal(a) && IsStrictlyNegativeReal(b);
      bool bothNonNegative = IsNonNegativeReal(a) && IsNonNegativeReal(b);
      bool valid = bothNonNegative || bothNegative;
      for (const Tree* dep : deps->children()) {
        if (!valid) {
          break;
        }
        const Tree* operand = dep->child(0);
        bool onVariable = Variables::IsVariableWithId(
            operand, Parametric::k_localVariableId);
        valid = (dep->isNonNull() && onVariable && (bothPositive || bothNegative)) ||
                ((dep->isNonNull() || dep->isRealPos()) && bothNonNegative &&
                 IsPositiveOnInterval(operand, !bothPositive,
                                      /* strict */ bothPositive));
      }
      if (valid) {
        return Integrate(symbol, a, b, integrand->child(0), force);
      }
      break;
    }
    case Type::Pow:
    case Type::PowReal: {
      const Tree* integrandBase = integrand->child(0);
      const Tree* integrandExp = integrandBase->nextTree();
      if (integrandExp->isPositiveInteger() &&
          Variables::IsVariableWithId(integrandBase,
                                      Parametric::k_localVariableId)) {
        /* int(x^n, x, a, b) = 1/(n+1) * (b^(n+1) - a^(n+1))
         * if n is a positive integer */
        // No need to LeaveScope on n since it is only an integer.
        return PatternMatching::CreateReduce(
            KMult(KPow(KAdd(KC, 1_e), -1_e),
                  KAdd(KPow(KB, KAdd(KC, 1_e)),
                       KMult(-1_e, KPow(KA, KAdd(KC, 1_e))))),
            {.KA = a, .KB = b, .KC = integrandExp});
      }
      Tree* result = nullptr;
          if ((integrandBase->isPow() || integrandBase->isPowReal()) &&
          integrandBase->child(1)->isRational() &&
          integrandExp->isRational() &&
          Variables::CanEnterOrLeaveScope(integrandBase->child(1))) {
        // (u^r)^s = u^(r*s) for u > 0
        TreeRef product = PatternMatching::CreateReduce(
            KMult(KA, KB), {.KA = integrandBase->child(1), .KB = integrandExp});
        Tree* power = IntegratePower(integrandBase->child(0), product, a, b,
                                     /* baseMustBePositive */ true);
        if (power) {
          // Replace the temporary exponent with the result
          product->moveTreeOverTree(power);
          result = product;
        } else {
          product->removeTree();
        }
      }
      if (!result && integrandExp->isMinusOne()) {
        result = IntegrateInverseSquarePlusConstant(integrandBase, a, b);
      }
      if (!result) {
        result = IntegratePower(integrandBase, integrandExp, a, b);
      }
      if (!result && integrandBase->isTrig() && integrandExp->isTwo()) {
        result = IntegrateSquaredTrig(integrandBase, a, b);
      }
      if (result) {
        return result;
      }
      break;
    }
    case Type::Exp: {
      if (Tree* result = IntegrateExp(integrand->child(0), a, b)) {
        return result;
      }
      break;
    }
    case Type::Ln: {
      if (Tree* result = IntegrateLn(integrand->child(0), a, b)) {
        return result;
      }
      break;
    }
    case Type::Trig: {
      PatternMatching::Context ctx;
      if (PatternMatching::Match(integrand->child(0), KMult(KA_s, KB), &ctx) &&
          Variables::IsVariableWithId(ctx.getTree(KB),
                                      Parametric::k_localVariableId)) {
        Tree* constant = PatternMatching::Create(KMult(KA_s), ctx);
        if (Variables::CanEnterOrLeaveScope(constant)) {
          /* int(sin(c*x), x, a, b) = 1/c * (cos(c*a) - cos(c*b))
           * int(cos(c*x), x, a, b) = 1/c * (sin(c*b) - sin(c*a)) */
          Variables::LeaveScope(constant);
          bool isSin = integrand->child(1)->isOne();
          TreeRef result = PatternMatching::CreateReduce(
              KMult(KPow(KC, -1_e),
                    KAdd(KTrig(KMult(KC, KA), KD),
                         KMult(-1_e, KTrig(KMult(KC, KB), KD)))),
              {
                  .KA = isSin ? a : b,
                  .KB = isSin ? b : a,
                  .KC = constant,
                  .KD = isSin ? 0_e : 1_e,
              });
          constant->removeTree();
          return result;
        }
        constant->removeTree();
      }
      if (Tree* result = IntegrateTrig(integrand, a, b)) {
        return result;
      }
      break;
    }

    default:
      break;
  }
  // Not handled
  return force
             ? PatternMatching::Create(
                   KIntegral(KA, KB, KC, KD),
                   {.KA = symbol, .KB = a, .KC = b, .KD = integrand}, {.KD = 1})
             : nullptr;
}

bool Integration::Reduce(Tree* e) {
  assert(e->isIntegral());
  static_assert(
      Parametric::k_variableIndex == 0 && Parametric::k_lowerBoundIndex == 1 &&
      Parametric::k_upperBoundIndex == 2 && Parametric::k_integrandIndex == 3);
  const Tree* symbol = e->child(0);
  const Tree* lowerBound = symbol->nextTree();
  const Tree* upperBound = lowerBound->nextTree();
  const Tree* integrand = upperBound->nextTree();
  /* Dependencies cannot be bubbled up outside of integrals because we need to
   * make sure the integrand is defined between bounds. Remove useless
   * dependencies here to still be able to reduce the integral if possible. */
  bool changed = Dependency::DeepRemoveUselessDependencies(e);
  Tree* integrandExpanded = integrand->cloneTree();
  /* Expand the integrand to improve output's approximation. This step could
   * rely on advanced reduction, or be moved in the multiplication case in
   * Integrate. */
  AdvancedReduction::DeepExpandAlgebraic(integrandExpanded);
  TreeRef result =
      Integrate(symbol, lowerBound, upperBound, integrandExpanded, false);
  integrandExpanded->removeTree();
  if (result) {
    // Add dependencies in bounds being real.
    SharedTreeStack->pushDepList(2);
    SharedTreeStack->pushReal();
    lowerBound->cloneTree();
    SharedTreeStack->pushReal();
    upperBound->cloneTree();
    result->cloneNodeAtNode(KDep);
    SystematicReduction::ShallowReduce(result->child(1));
    SystematicReduction::ShallowReduce(result);
    e->moveTreeOverTree(result);
    return true;
  }
  return changed;
}

}  // namespace Poincare::Internal
