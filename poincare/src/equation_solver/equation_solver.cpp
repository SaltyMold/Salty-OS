#include "equation_solver.h"

#include <algorithm>
#include <cmath>

#include <poincare/cas.h>
#include <poincare/equation_solver/equation_solver.h>
#include <poincare/helpers/polynomial.h>
#include <poincare/numeric_solver/solver.h>
#include <poincare/numeric_solver/zoom.h>
#include <poincare/preferences.h>
#include <poincare/src/expression/advanced_reduction.h>
#include <poincare/src/expression/approximation.h>
#include <poincare/src/expression/dependency.h>
#include <poincare/src/expression/integer.h>
#include <poincare/src/expression/rational.h>
#include <poincare/src/expression/list.h>
#include <poincare/src/expression/matrix.h>
#include <poincare/src/expression/number.h>
#include <poincare/src/expression/polynomial.h>
#include <poincare/src/expression/projection.h>
#include <poincare/src/expression/properties.h>
#include <poincare/src/expression/sign.h>
#include <poincare/src/expression/simplification.h>
#include <poincare/src/expression/symbol.h>
#include <poincare/src/expression/systematic_reduction.h>
#include <poincare/src/expression/variables.h>
#include <poincare/src/memory/n_ary.h>
#include <poincare/src/memory/pattern_matching.h>
#include <poincare/src/memory/tree.h>
#include <poincare/src/memory/tree_helpers.h>
#include <poincare/src/memory/tree_ref.h>
#include <poincare/src/numeric_solver/roots.h>
#include <poincare/symbol_context.h>

using namespace Poincare::NumericSolver;

namespace Poincare::EquationSolver {

void VariableArray::fillWithList(const Internal::Tree* list) {
  assert(list->isList() &&
         static_cast<size_t>(list->numberOfChildren()) <= capacity());
  clear();
  for (const Internal::Tree* variable : list->children()) {
    push(SymbolHelper::GetName(variable));
  }
}

}  // namespace Poincare::EquationSolver

namespace Poincare::Internal::EquationSolver {
using namespace Poincare::EquationSolver;

constexpr static char k_parameterPrefix = 't';

/* This is used by both ExactSolve and ApproximateSolve.
 * It computes the EquationMetadata, and reduces the equation list. */
PreprocessingResult PreprocessEquationList(
    const Tree* equationList,
    const SimplificationParameters& simplificationParameters,
    UnknownSelectionStrategy selectionStrategy) {
  assert(equationList->isList());

  EquationMetadata equationMetadata;

  // Step 1. Retrieve user symbols and infer the list of unknowns
  const SymbolContext& symbolContext = simplificationParameters.user.context;
  Tree* userVariables =
      Variables::GetUserVariables(equationList, symbolContext);
  assert(userVariables->isList());

  VariableArray undefinedVariables;
  /* The total number can be over the capacity of VariableArray. Either:
   * - The total number of unknowns (undefined + eventually defined) overloads
   * the capacity of VariableArray. In this case the solving will fail with the
   * error TooManyVariables.
   * - Only the number of defined variables overloads the capacity of
   * VariableArray. In this case the solving continues. The array just won't
   * hold the extra defined variables, which is not that bad since it's only
   * used to display to the user which already defined variables were used.
   */
  size_t nDefinedVariables = 0;
  size_t nUndefinedVariables = 0;

  for (Tree* userVariable : userVariables->children()) {
    const char* variableName = Symbol::GetName(userVariable);
    if (symbolContext.expressionForSymbol(userVariable)) {
      if (!equationMetadata.definedVariables.isFull()) {
        equationMetadata.definedVariables.push(variableName);
      }
      nDefinedVariables++;
    } else {
      if (!undefinedVariables.isFull()) {
        undefinedVariables.push(variableName);
      }
      nUndefinedVariables++;
    }
  }

  switch (selectionStrategy) {
    case UnknownSelectionStrategy::OnlyUndefinedSymbols:
      equationMetadata.overrideDefinedVariables = false;
      break;
    case UnknownSelectionStrategy::AllSymbols:
      equationMetadata.overrideDefinedVariables =
          equationMetadata.definedVariables.size() > 0;
      break;
    case UnknownSelectionStrategy::MaxOneSymbol:
      equationMetadata.overrideDefinedVariables =
          (undefinedVariables.size() == 0 &&
           equationMetadata.definedVariables.size() == 1);
      break;
    default:
      OMG_UNREACHABLE;
  }

  size_t expectedNumberOfUnknowns =
      nUndefinedVariables +
      (equationMetadata.overrideDefinedVariables ? nDefinedVariables : 0);

  Error error = Error::NoError;
  if (expectedNumberOfUnknowns > k_maxNumberOfExactSolutions ||
      (selectionStrategy == UnknownSelectionStrategy::MaxOneSymbol &&
       expectedNumberOfUnknowns > 1)) {
    error = Error::TooManyVariables;
  } else if ((equationList->numberOfChildren() > 1 ||
              expectedNumberOfUnknowns > 1) &&
             SharedExamMode->forbidSimultaneousEquationSolver()) {
    error = Error::DisabledInExamMode;
  }

  if (error != Error::NoError) {
    userVariables->removeTree();
    return {.error = error, .equationMetadata = equationMetadata};
  }

  if (equationMetadata.overrideDefinedVariables) {
    equationMetadata.unknownVariables.fillWithList(userVariables);
  } else {
    equationMetadata.unknownVariables = undefinedVariables;
  }

  assert(equationMetadata.unknownVariables.size() == expectedNumberOfUnknowns);
  userVariables->removeTree();

  SimplificationParameters updatedSimplificationParameters =
      simplificationParameters;

  updatedSimplificationParameters.projectionPolicy.symbolic =
      equationMetadata.overrideDefinedVariables
          ? SymbolicComputation::ReplaceDefinedFunctions
          : SymbolicComputation::ReplaceDefinedSymbols;

  /* Step 2. Update complex format from equationList
   * NOTE: This must be done after deciding the symbolic computation mode */
#if POINCARE_COMPLEX
  updatedSimplificationParameters.user.complexFormat =
      Projection::PreferredComplexFormat(
          equationList, updatedSimplificationParameters.user.complexFormat,
          updatedSimplificationParameters.projectionPolicy.symbolic,
          updatedSimplificationParameters.user.context);
#endif

  equationMetadata.complexFormat =
      updatedSimplificationParameters.user.complexFormat;

  // Step 3. Clone and simplify the equations

  Tree* reducedEquationList = equationList->cloneTree();

  // Step 3.1. Replace KEqual with KSub
  for (Tree* equation : reducedEquationList->children()) {
    Internal::PatternMatching::MatchReplace(equation, KEqual(KA, KB),
                                            KSub(KA, KB));
  }

  /* The symbols should be replaced in this order :
   *  - User functions (because they can hide UserVariables and local symbols)
   *  - UserVariables into unkowns (because they have a different
   * ComplexProperties)
   *  - Local symbols into variables (Done in ProjectAndReduce)
   *  - Reduction (Done in ProjectAndReduce). */

  // Step 3.2. Replace UserFunctions
  Projection::DeepReplaceUserSymbol(
      reducedEquationList, symbolContext,
      SymbolicComputation::ReplaceDefinedFunctions);

  // Step 3.3. Replace unknowns

  for (size_t i = 0; i < equationMetadata.unknownVariables.size(); i++) {
    const char* variable = equationMetadata.unknownVariables[i].data();
    // TODO: Use a more precise ComplexProperties when possible for better
    // reduction.
    Variables::ReplaceUserVariable(
        reducedEquationList, variable, i,
        equationMetadata.complexFormat == ComplexFormat::Real
            ? ComplexProperties::RealFinite()
            : ComplexProperties::Finite());
  }

  // Step 3.4. Project (replace local symbols) and reduce

  Dimension dimension = Simplification::ProjectAndReduce(
      reducedEquationList, updatedSimplificationParameters);
  if (dimension.isUnit()) {
    error = Error::EquationUndefined;
  } else if (!reducedEquationList->isList()) {
    error = Error::EquationUndefined;
  } else {
    for (const Tree* equation : reducedEquationList->children()) {
      if (equation->isUndefined()) {
        if (equation->isNonReal()) {
          error = Error::EquationNonReal;
          continue;  // Continue in case another equation is undefined
        }
        error = Error::EquationUndefined;
        break;
      }
    }
  }
  if (error != Error::NoError) {
    reducedEquationList->removeTree();
    return {.error = error, .equationMetadata = equationMetadata};
  }

  return {.reducedEquationList = reducedEquationList,
          .equationMetadata = equationMetadata,
          .dimension = dimension};
}

/* Return list of linear coefficients for each variables and final constant. */
static Tree* GetLinearCoefficients(const Tree* equation,
                                   const EquationMetadata& equationMetadata) {
  TreeRef result = List::PushEmpty();
  TreeRef eq = equation->cloneTree();
  /* TODO: y*(1+x) is not handled by PolynomialParser. We expand everything as
   * temporary workaround. */
  SystematicReduction::DeepReduce(eq);
  AdvancedReduction::DeepExpandAlgebraic(eq);
  Dependency::DeepRemoveUselessDependencies(eq);
  uint8_t numberOfVariables = equationMetadata.unknownVariables.size();
  /* TODO If [eq] still has dependency, they will not be handled by Parse */
  for (uint8_t i = 0; i < numberOfVariables; i++) {
    // TODO: PolynomialParser::Parse may need to handle more block types.
    // TODO: Use user parameters for a RealUnkown sign ?
    Tree* polynomial = PolynomialParser::Parse(
        eq, Variables::Variable(
                i, equationMetadata.complexFormat == ComplexFormat::Real
                       ? ComplexProperties::RealFinite()
                       : ComplexProperties::Finite()));
    if (!polynomial) {
      // equation is not polynomial
      SharedTreeStack->dropBlocksFrom(result);
      return nullptr;
    }
    if (!polynomial->isPolynomial()) {
      // eq did not depend on variable. Continue.
      eq = polynomial;
      NAry::AddChild(result, SharedTreeStack->pushZero());
      continue;
    }
    if (Polynomial::Degree(polynomial) != 1) {
      /* Degree is supposed to be 0 or 1. Otherwise, it means that equation
       * is 'undefined' due to the reduction of 0*inf for example.
       * (ie, x*y*inf = 0) */
      polynomial->removeTree();
      result->removeTree();
      return nullptr;
    }
    bool nullConstant = (Polynomial::NumberOfTerms(polynomial) == 1);
    /* The equation can be written: a_1*x+a_0 with a_1 and a_0 x-independent.
     * The equation supposed to be linear in all variables, so we can look for
     * the coefficients linked to the other variables in a_0. */
    // Pilfer polynomial result : [P][Variable][Coeff1][?Coeff0]
    polynomial->removeNode();  // Remove Node : [Variable][Coeff1][?Coeff0]
    polynomial->removeTree();  // Remove Variable : [Coeff1][?Coeff0]
    // Update eq to follow [Coeff0] if it exists for next variables.
    eq = nullConstant ? SharedTreeStack->pushZero() : polynomial->nextTree();
    if (Variables::HasVariables(polynomial) ||
        (i == numberOfVariables - 1 && Variables::HasVariables(eq))) {
      /* The expression can be linear on all coefficients taken one by one but
       * non-linear (ex: xy = 2). We delete the results and return false if one
       * of the coefficients (or last constant term) contains a variable. */
      eq->removeTree();
      polynomial->removeTree();
      result->removeTree();
      return nullptr;
    }
    /* This will detach [Coeff1] into result, leaving eq alone and polynomial
     * properly pilfered. */
    NAry::AddChild(result, polynomial);
  }
  // Constant term is remaining [Coeff0].
  Tree* constant = eq->detachTree();
  NAry::AddChild(result, constant);
  return result;
}

static uint32_t TagParametersUsedAsVariables(VariableArray variables) {
  uint32_t tags = 0;
  constexpr size_t k_maxIndex = OMG::BitHelper::numberOfBitsIn(tags);
  constexpr size_t k_maxNumberOfDigits =
      OMG::Print::LengthOfUInt32(OMG::Base::Decimal, k_maxIndex);
  /* Only check local variables that may not have a global definition. The
   * others  will be checked for later. */
  for (size_t i = 0; i < variables.size(); i++) {
    // Set the k-th bit in tags if name == "t{k}" and 0th if name is "t"
    const char* variable = variables[i].data();
    if (variable[0] != k_parameterPrefix) {
      continue;
    }
    if (variable[1] == '\0') {
      OMG::BitHelper::setBitAtIndex(tags, 0, true);
      continue;
    }
    size_t index =
        OMG::Print::ParseDecimalInt(&variable[1], k_maxNumberOfDigits);
    if (index > 0 && index < k_maxIndex) {
      OMG::BitHelper::setBitAtIndex(tags, index, true);
    }
  }
  return tags;
}

/* Return the userVariable for the next additional parameter variable. */
static Tree* GetNextParameterSymbol(size_t* parameterIndex,
                                    uint32_t usedParameterIndices,
                                    const SymbolContext& symbolContext) {
  /* Equation had more solution and introduced new unknowns variables, name
   * them 't' + 2 digits + '\0' */
  constexpr size_t k_parameterNameSize = 1 + 2 + 1;
  constexpr size_t k_maxIndex =
      OMG::BitHelper::numberOfBitsIn(usedParameterIndices);
  char parameterName[k_parameterNameSize] = {k_parameterPrefix};
  while (*parameterIndex < k_maxIndex) {
    // Skip already used parameter indices in local variables
    while (OMG::BitHelper::bitAtIndex(usedParameterIndices, *parameterIndex)) {
      (*parameterIndex)++;
      assert(*parameterIndex < k_maxIndex);
    }
    size_t parameterNameLength =
        *parameterIndex == 0
            ? 1
            : 1 + OMG::Print::IntLeft(*parameterIndex, parameterName + 1,
                                      k_parameterNameSize - 2);
    (*parameterIndex)++;
    assert(parameterNameLength >= 1 &&
           parameterNameLength < k_parameterNameSize);
    parameterName[parameterNameLength] = 0;
    Tree* symbol = SharedTreeStack->pushUserVariable(parameterName,
                                                     parameterNameLength + 1);
    if (!symbolContext.expressionForSymbol(symbol)) {
      return symbol;
    }
    // Skip already used parameter indices in global variables
    symbol->removeTree();
  }
  OMG_UNREACHABLE;
}

/* Checks if the equationList is a linear system, and if so, computes the
 * solutions. The equationMetada passed as arguments are contained in the
 * returned SolverResult.  */
static SolverResult SolveLinearSystem(const Tree* reducedEquationList,
                                      const EquationMetadata& equationMetadata,
                                      const SymbolContext& symbolContext) {
  SolutionMetadata solutionMetadata{
      .solvingMethod = SolvingMethod::LinearSystem,
      .solutionType = SolutionType::Exact,
      .degree = 1,
  };

  // Solve without dependencies
  Tree* equationListWithoutDep =
      SharedTreeStack->pushList(reducedEquationList->numberOfChildren());
  for (const Tree* equation : reducedEquationList->children()) {
    Dependency::SafeMain(equation)->cloneTree();
  }

  // n unknown variables and rows equations
  int n = equationMetadata.unknownVariables.size();
  uint8_t cols = n + 1;
  uint8_t rows = reducedEquationList->numberOfChildren();
  TreeRef matrix = SharedTreeStack->pushMatrix(0, 0);
  int m = reducedEquationList->numberOfChildren();

  // Create the matrix (A|b) for the equation Ax=b;
  for (const Tree* equation : equationListWithoutDep->children()) {
    Tree* coefficients = GetLinearCoefficients(equation, equationMetadata);
    if (!coefficients) {
      matrix->removeTree();
      equationListWithoutDep->removeTree();
      return {
          .error = Error::NonLinearSystem,
          .equationMetadata = equationMetadata,
          .solutionMetadata = solutionMetadata,
      };
    }
    assert(coefficients->numberOfChildren() == cols);
    // Invert constant because Ax=b is represented by Ax-b
    Tree* constant = coefficients->lastChild();
    PatternMatching::MatchReplaceReduce(constant, KA, KMult(-1_e, KA));
    coefficients->removeNode();
    Matrix::SetNumberOfColumns(matrix, cols);
    Matrix::SetNumberOfRows(matrix, Matrix::NumberOfRows(matrix) + 1);
  }
  assert(Matrix::NumberOfRows(matrix) == rows);
  // Compute the rank of (A|b)
  int rank = Matrix::CanonizeAndRank(matrix);
  if (rank == Matrix::k_failedToCanonizeRank) {
    matrix->removeTree();
    equationListWithoutDep->removeTree();
    return {
        .error = Error::EquationUndefined,
        .equationMetadata = equationMetadata,
        .solutionMetadata = solutionMetadata,
    };
  }
  const Tree* coefficient = matrix->child(0);
  for (uint8_t row = 0; row < rows; row++) {
    bool allCoefficientsNull = true;
    for (uint8_t col = 0; col < n; col++) {
      if (allCoefficientsNull && !Number::IsNull(coefficient)) {
        allCoefficientsNull = false;
      }
      coefficient = coefficient->nextTree();
    }
    if (allCoefficientsNull && !Number::IsNull(coefficient)) {
      /* Row describes an equation of the form '0=b', the system has no
       * solution. */
      matrix->removeTree();
      equationListWithoutDep->removeTree();
      return {.exactSolutionList = List::PushEmpty(),
              .equationMetadata = equationMetadata,
              .solutionMetadata = solutionMetadata};
    }
    coefficient = coefficient->nextTree();
  }

  size_t firstExtraVariableId = equationMetadata.unknownVariables.size();
  size_t numberOfExtraVariables = 0;

  if (rank != n || n <= 0) {
    solutionMetadata.solutionType = SolutionType::Formal;
#if POINCARE_NO_INFINITE_SYSTEMS
    (void)m;
    matrix->removeTree();
    equationListWithoutDep->removeTree();
    return {.exactSolutionList = List::PushEmpty(),
            .equationMetadata = equationMetadata,
            .solutionMetadata = solutionMetadata};
#else
    /* The system is insufficiently qualified: bind the value of n-rank
     * variables to parameters. */
    int variable = n - 1;
    int row = m - 1;
    int firstVariableInRow = -1;
    while (variable >= 0) {
      // Find the first variable with a non-null coefficient in the current row
      if (row >= 0) {
        for (int col = 0; firstVariableInRow < 0 && col < n; col++) {
          if (!Number::IsNull(Matrix::Child(matrix, row, col))) {
            firstVariableInRow = col;
          }
        }

        if (firstVariableInRow < 0 || firstVariableInRow == variable) {
          /* If firstVariableInRow < 0, the row is null and provides no
           * information. If variable is the first with a non-null coefficient,
           * the current row uniquely qualifies it, no need to bind a parameter
           * to it. */
          row--;
          if (firstVariableInRow == variable) {
            variable--;
          }
          firstVariableInRow = -1;
          continue;
        }
      }
      /* If row < 0, there are still unbound variables after scanning all the
       * row, so simply bind them all. */

      assert(firstVariableInRow < variable);
      /* No row uniquely qualifies the current variable, bind it to a parameter.
       * Add the row variable=parameter to increase the rank of the system. */
      for (int i = 0; i < n; i++) {
        (i == variable ? 1_e : 0_e)->cloneTree();
      }
      // Push a finite variable starting from firstExtraVariableId
      SharedTreeStack->pushVar(firstExtraVariableId + numberOfExtraVariables,
                               ComplexProperties::Finite());
      numberOfExtraVariables++;
      rows = m + 1;
      Matrix::SetDimensions(matrix, ++m, n + 1);
      variable--;
    }

    // We added rows to the matrix, floats might need to be bubbled up.
    SystematicReduction::ShallowReduce(matrix);
    /* forceCanonization = true so that canonization still happens even if
     * t.approximate() is NAN. If other children of ab had an undef
     * approximation, the resolution would already have failed at
     * reduction of the equation list. */
    rank = Matrix::CanonizeAndRank(matrix, true);
    if (rank == Matrix::k_failedToCanonizeRank) {
      matrix->removeTree();
      equationListWithoutDep->removeTree();
      return {.error = Error::EquationUndefined,
              .equationMetadata = equationMetadata,
              .solutionMetadata = solutionMetadata};
    }
#endif
  }
  assert(rank == n);

  /* The rank is equal to the number of variables: the system has n
   * solutions, and after canonization their values are the first n values on
   * the last column. */
  TreeRef equationListClone = reducedEquationList->cloneTree();
  Tree* child = matrix->child(0);
  for (uint8_t row = 0; row < rows; row++) {
    for (uint8_t col = 0; col < cols; col++) {
      if (row < n && col == cols - 1) {
        /* Replace the solution in the equation list to check later that it
         * respects the dependencies. */
        Variables::Replace(equationListClone, row, child, false, false);
        /* Reduce the solution. RowCanonize only applies systematic reduction,
         * so we need to apply advanced reduction.
         * TODO: Should rowCanonize advance reduce ? */
        assert(!Simplification::ReduceSystem(
            child, ReductionPolicy{.advanced = false}));
        Simplification::ReduceSystem(child, ReductionPolicy{.advanced = true});
        // Continue to preserve TreeStack integrity
        child = child->nextTree();
      } else {
        child->removeTree();
      }
    }
  }
  matrix->moveNodeOverNode(SharedTreeStack->pushList(n));
  Dependency::DeepRemoveUselessDependencies(equationListClone);

  // Make sure the solution satisfies dependencies in equations
  assert(equationListClone->isList());
  for (const Tree* equation : equationListClone->children()) {
    if (equation->isUndefined()) {
      equationListClone->removeTree();
      matrix->removeTree();
      equationListWithoutDep->removeTree();
      return {.exactSolutionList = List::PushEmpty(),
              .equationMetadata = equationMetadata,
              .solutionMetadata = solutionMetadata};
    }
    if (equation->isDep()) {
      // Approximate if the equation is monovariable and different from 0=0
      Error error = (n == 1 && !Number::IsNull(Dependency::Main(equation)))
                        ? Error::RequireApproximateSolution
                        : Error::EquationUnhandled;
      equationListClone->removeTree();
      matrix->removeTree();
      equationListWithoutDep->removeTree();
      return {.error = error,
              .equationMetadata = equationMetadata,
              .solutionMetadata = solutionMetadata};
    }
  }
  equationListClone->removeTree();
  equationListWithoutDep->removeTree();

  // If the solution is formal, replace the extra variables with t, t1, t2, etc.
  if (numberOfExtraVariables > 0) {
    // Start at 0 ("t") instead of 1 ("t1") if there is only one variable
    size_t parameterIndex = (numberOfExtraVariables > 1) ? 1 : 0;
    uint32_t usedParameterIndices =
        TagParametersUsedAsVariables(equationMetadata.unknownVariables);
    size_t lastExtraVariableId = firstExtraVariableId + numberOfExtraVariables;
    for (size_t j = firstExtraVariableId; j < lastExtraVariableId; j++) {
      // Generate a unique identifier t? that does not collide with variables.
      TreeRef symbol = GetNextParameterSymbol(
          &parameterIndex, usedParameterIndices, symbolContext);
      Variables::Replace(matrix, j, symbol, false, false);
      symbol->removeTree();
    }
  }

  return {.exactSolutionList = matrix,
          .equationMetadata = equationMetadata,
          .solutionMetadata = solutionMetadata};
}

#if POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE > 1
/* Checks if the equationList is a deg 2 or 3 polynomial, and if so, computes
 * the solutions. The equationMetada passed as arguments are contained in the
 * returned SolverResult. */
static SolverResult SolvePolynomial(const Tree* simplifiedEquationList,
                                    const EquationMetadata& equationMetadata) {
  assert(simplifiedEquationList->isList() &&
         simplifiedEquationList->numberOfChildren() == 1);

  SolutionMetadata solutionMetadata{
      .solvingMethod = SolvingMethod::PolynomialMonovariable,
      .solutionType = SolutionType::Exact,
  };

  Tree* equation = simplifiedEquationList->child(0)->cloneTree();
  // TODO: expansion should be done only once
  SystematicReduction::DeepReduce(equation);
  AdvancedReduction::DeepExpandAlgebraic(equation);
  Dependency::DeepRemoveUselessDependencies(equation);
  // Solve without dependencies
  Tree* equationWithoutDep = Dependency::SafeMain(equation)->cloneTree();
  Tree* polynomial = PolynomialParser::Parse(
      equationWithoutDep,
      Variables::Variable(0,
                          equationMetadata.complexFormat == ComplexFormat::Real
                              ? ComplexProperties::RealFinite()
                              : ComplexProperties::Finite()));
  if (!polynomial) {
    SharedTreeStack->dropBlocksFrom(equation);
    return {.error = Error::RequireApproximateSolution,
            .equationMetadata = equationMetadata,
            .solutionMetadata = solutionMetadata};
  }

  const Tree* coefficients[PolynomialHelpers::NumberOfCoefficients(
      PolynomialHelpers::k_maxSolvableDegree)] = {};
  size_t degree = Polynomial::Degree(polynomial);
  if (degree > PolynomialHelpers::k_maxSolvableDegree) {
    SharedTreeStack->dropBlocksFrom(equation);
    return {.error = Error::RequireApproximateSolution,
            .equationMetadata = equationMetadata,
            .solutionMetadata = solutionMetadata};
  }

  size_t numberOfTerms = Polynomial::NumberOfTerms(polynomial);
  const Tree* coefficient = Polynomial::LeadingCoefficient(polynomial);
  for (size_t i = 0; i < numberOfTerms; i++) {
    size_t exponent =
        Polynomial::ExponentAtIndex(polynomial, static_cast<int>(i));
    if (exponent < PolynomialHelpers::NumberOfCoefficients(
                       PolynomialHelpers::k_maxSolvableDegree)) {
      coefficients[exponent] = coefficient;
    }
    coefficient = coefficient->nextTree();
  }
  for (const Tree*& coef : coefficients) {
    if (coef == nullptr) {
      coef = 0_e;
    }
  }

  assert(degree >= 2 && degree <= POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE);
  TreeRef discriminant;
  if (degree == 2) {
    discriminant =
        Roots::QuadraticDiscriminant(coefficients[2], coefficients[1],
                                     coefficients[0], ReductionTarget::System);
  } else if constexpr (3 <= POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE) {
    assert(degree == 3);
    discriminant = Roots::CubicDiscriminant(coefficients[3], coefficients[2],
                                            coefficients[1], coefficients[0],
                                            ReductionTarget::System);
  }
  /* Exact solutions are computed, except for some of the cubic polynomials that
   * require Cardano's method, in which case approximate solutions are computed.
   * TODO: the "fastCardanoMethod" parameter needs to be exposed at upper
   * levels. */
  TreeRef solutionList;
  if (degree == 2) {
    solutionList = Roots::Quadratic(coefficients[2], coefficients[1],
                                    coefficients[0], discriminant);
  } else if constexpr (3 <= POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE) {
    solutionList =
        Roots::Cubic(coefficients[3], coefficients[2], coefficients[1],
                     coefficients[0], discriminant, true);
  }
  /* TODO: When all coefficients are real, the number of real solutions needs to
   * be checked in an assert (looking at the discrimant sign). The verification
   * function would be similar to Roots::ApproximateRootsOfRealCubic, but
   * without approximation. */
  polynomial->removeTree();

  // The quadratic / cubic solver may have failed to find exact solutions
  if (solutionList->isUndefined()) {
    SharedTreeStack->dropBlocksFrom(equation);
    return {.error = Error::RequireApproximateSolution,
            .equationMetadata = equationMetadata,
            .solutionMetadata = solutionMetadata};
  }

  // Enhance solutions and make sure they satisfy dependencies in the equation
  assert(solutionList->isList());
  size_t numberOfSolutions = solutionList->numberOfChildren();
  Tree* solution = solutionList->nextNode();  // solutionList could be empty
  TreeRef end = pushEndMarker(solutionList);
  while (solution != end) {
    if (equation->isDep()) {
      /* Replace the solution in the equation and check that all dependencies
       * are resolved.
       * For optimization, replace the main expression with zero
       * because we only want to check dependencies. */
      Tree* clonedEquation = SharedTreeStack->pushDep();
      (0_e)->cloneNode();
      Dependency::Dependencies(equation)->cloneTree();
      Variables::Replace(clonedEquation, 0, solution, false, false);
      Dependency::DeepRemoveUselessDependencies(clonedEquation);
      bool invalidSolution = clonedEquation->isUndefined();
      bool remainingDependency = clonedEquation->isDep();
      clonedEquation->removeTree();
      if (invalidSolution) {
        solution->removeTree();
        numberOfSolutions--;
        continue;
      }
      if (remainingDependency) {
        SharedTreeStack->dropBlocksFrom(equation);
        return {.error = Error::RequireApproximateSolution,
                .equationMetadata = equationMetadata,
                .solutionMetadata = solutionMetadata};
      }
    }
    // solution has already been reduced.
    assert(!Simplification::ReduceSystem(solution,
                                         ReductionPolicy{.advanced = false}));
    solution = solution->nextTree();
  }
  removeMarker(end);
  NAry::SetNumberOfChildren(solutionList, numberOfSolutions);
  equation->removeTree();

  // Discriminant was reduced with a System target for computation
  Roots::ApplyAdditionalReduction(discriminant, ReductionTarget::User);
  NAry::AddChild(solutionList, discriminant);
  solutionMetadata.degree = static_cast<int>(degree);
  return {.exactSolutionList = solutionList,
          .equationMetadata = equationMetadata,
          .solutionMetadata = solutionMetadata};
}

/* Exact solving of some transcendental equations (exp, ln, cos, sin, tan,
 * rational powers of the unknown...).
 *
 * The idea is to find a "kernel" K(x) (e.g. exp(2x), cos(3x+1), ln(x), x^4)
 * such that the equation is a polynomial of degree <= 3 in y = K(x). The
 * polynomial is solved exactly, then every real root y is inverted:
 *   K(x) = y  <=>  g(x) = s*v + shift + period*k
 * Solutions of periodic families are enumerated for the integers k such that
 * the solution lies in the solving window. Every candidate is
 * finally checked numerically against the original equation.
 *
 * This cannot solve every equation: equations needing special functions (e.g.
 * x*e^x=1) or mixing several kernels are left to the approximate solver. */
namespace Transcendental {

constexpr int k_maxDepth = 3;
constexpr int k_maxPeriodsPerBranch = 12;
constexpr int k_maxSolutions = 8;
constexpr int k_maxCandidates = 64;
constexpr int k_maxKernels = 4;

struct Context {
  // Set when solutions might be missing (periodic families, complex roots)
  bool incomplete = false;
  // Solutions of periodic families are only computed in this window
  double windowMin = -10.0;
  double windowMax = 10.0;
  // Set when a periodic family was enumerated in the window
  bool usesWindow = false;
};

static double Approx(const Tree* e) {
  return Approximation::To<double>(e, Approximation::Parameters{});
}

static const Tree* StackTop() {
  return Tree::FromBlocks(SharedTreeStack->lastBlock());
}

static bool IsUnknown(const Tree* e) {
  return e->isVar() && Variables::IsVariableWithId(e, 0);
}

static const Tree* FindUnknown(const Tree* e) {
  for (const Tree* n : e->selfAndDescendants()) {
    if (IsUnknown(n)) {
      return n;
    }
  }
  return nullptr;
}

static bool DependsOnUnknown(const Tree* e) { return FindUnknown(e) != nullptr; }

/* Clone e and replace every subtree for which matcher returns a tree. The
 * matcher must push exactly the replacement tree on the stack (or nothing). */
template <typename Matcher>
static TreeRef CloneAndReplace(const Tree* e, Matcher matcher) {
  TreeRef clone = e->cloneTree();
  Tree* node = clone;
  while (node != clone->nextTree()) {
    Tree* replacement = matcher(static_cast<const Tree*>(node));
    if (replacement) {
      node = node->moveTreeOverTree(replacement)->nextTree();
    } else {
      node = node->nextNode();
    }
  }
  return clone;
}

// g = a*x + b with a and b independent of the unknown.
static bool GetAffine(const Tree* g, const Tree* unknown, TreeRef* a,
                      TreeRef* b) {
  const Tree* mark = StackTop();
  Tree* copy = g->cloneTree();
  Tree* polynomial = PolynomialParser::Parse(copy, unknown);
  if (!polynomial || Polynomial::Degree(polynomial) != 1) {
    SharedTreeStack->dropBlocksFrom(mark);
    return false;
  }
  TreeRef coefA, coefB;
  size_t numberOfTerms = Polynomial::NumberOfTerms(polynomial);
  const Tree* coefficient = Polynomial::LeadingCoefficient(polynomial);
  for (size_t i = 0; i < numberOfTerms; i++) {
    size_t exponent =
        Polynomial::ExponentAtIndex(polynomial, static_cast<int>(i));
    if (exponent == 1) {
      coefA = coefficient->cloneTree();
    } else if (exponent == 0) {
      coefB = coefficient->cloneTree();
    }
    coefficient = coefficient->nextTree();
  }
  if (!coefA) {
    SharedTreeStack->dropBlocksFrom(mark);
    return false;
  }
  if (!coefB) {
    coefB = (0_e)->cloneTree();
  }
  polynomial->removeTree();
  if (DependsOnUnknown(coefA) || DependsOnUnknown(coefB)) {
    SharedTreeStack->dropBlocksFrom(mark);
    return false;
  }
  *a = coefA;
  *b = coefB;
  return true;
}

/* Multiply by variable^m so that no negative power of variable remains. */
static TreeRef ClearNegativePowers(TreeRef e, const Tree* variable) {
  int m = 0;
  for (const Tree* n : e->selfAndDescendants()) {
    if (n->isPow() && n->child(0)->treeIsIdenticalTo(variable) &&
        Integer::Is<int>(n->child(1))) {
      int exponent = Integer::Handler(n->child(1)).to<int>();
      if (exponent < 0 && -exponent > m) {
        m = -exponent;
      }
    }
  }
  if (m == 0) {
    return e;
  }
  TreeRef mTree = Integer::Push(m);
  return PatternMatching::CreateReduce(
      KMult(KA, KPow(KB, KC)), {.KA = e, .KB = variable, .KC = mTree});
}

/* Push the list of the real roots (in variable) of an expression that is a
 * polynomial of degree 1 to 3. Return an uninitialized ref (and push nothing)
 * if it is not the case. */
static TreeRef RealRootsOfPolynomial(const Tree* expression,
                                     const Tree* variable) {
  const Tree* mark = StackTop();
  Tree* equation = expression->cloneTree();
  SystematicReduction::DeepReduce(equation);
  AdvancedReduction::DeepExpandAlgebraic(equation);
  Dependency::DeepRemoveUselessDependencies(equation);
  Tree* withoutDep = Dependency::SafeMain(equation)->cloneTree();
  if (!Variables::HasVariable(withoutDep, variable)) {
    // Constant equation
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  Tree* polynomial = PolynomialParser::Parse(withoutDep, variable);
  if (!polynomial) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  size_t degree = Polynomial::Degree(polynomial);
  if (degree == 0 || degree > PolynomialHelpers::k_maxSolvableDegree) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  const Tree* coefficients[PolynomialHelpers::NumberOfCoefficients(
      PolynomialHelpers::k_maxSolvableDegree)] = {};
  size_t numberOfTerms = Polynomial::NumberOfTerms(polynomial);
  const Tree* coefficient = Polynomial::LeadingCoefficient(polynomial);
  for (size_t i = 0; i < numberOfTerms; i++) {
    size_t exponent =
        Polynomial::ExponentAtIndex(polynomial, static_cast<int>(i));
    if (exponent < PolynomialHelpers::NumberOfCoefficients(
                       PolynomialHelpers::k_maxSolvableDegree)) {
      coefficients[exponent] = coefficient;
    }
    coefficient = coefficient->nextTree();
  }
  for (const Tree*& coef : coefficients) {
    if (coef == nullptr) {
      coef = 0_e;
    }
  }
  TreeRef roots;
  if (degree == 1) {
    TreeRef root = Roots::Linear(coefficients[1], coefficients[0]);
    roots = List::PushEmpty();
    NAry::AddChild(roots, root);
  } else if (degree == 2) {
    TreeRef discriminant =
        Roots::QuadraticDiscriminant(coefficients[2], coefficients[1],
                                     coefficients[0], ReductionTarget::System);
    roots = Roots::Quadratic(coefficients[2], coefficients[1], coefficients[0],
                             discriminant);
  } else if constexpr (3 <= POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE) {
    TreeRef discriminant = Roots::CubicDiscriminant(
        coefficients[3], coefficients[2], coefficients[1], coefficients[0],
        ReductionTarget::System);
    roots = Roots::Cubic(coefficients[3], coefficients[2], coefficients[1],
                         coefficients[0], discriminant, true);
  }
  if (!roots || !roots->isList()) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  // Keep only real roots
  for (int i = roots->numberOfChildren() - 1; i >= 0; i--) {
    if (!std::isfinite(Approx(roots->child(i)))) {
      NAry::RemoveChildAtIndex(roots, i);
    }
  }
  return roots;
}

static TreeRef Solve(const Tree* f, Context* context, int depth);

/* Add to list the exact solutions of g(x) = s*v + shift + period*k, for the
 * integers k such that x is in the window if period is not null.
 * Return false on failure. */
static bool SolveForArgument(TreeRef list, const Tree* g, const Tree* unknown,
                             TreeRef v, int s, TreeRef shift, TreeRef period,
                             Context* context, int depth) {
  /* v, shift and period are on the stack after list: adding a solution in list
   * moves them, so they must be refs and be read again after each addition. */
  const Tree* zero = 0_e;
  auto get = [&](const TreeRef& ref) -> const Tree* {
    return ref ? static_cast<const Tree*>(static_cast<Tree*>(ref)) : zero;
  };
  TreeRef a, b;
  if (GetAffine(g, unknown, &a, &b)) {
    double ad = Approx(a);
    double bd = Approx(b);
    if (!std::isfinite(ad) || !std::isfinite(bd) || ad == 0.0) {
      return false;
    }
    double target = s * Approx(v) + Approx(get(shift));
    if (!std::isfinite(target)) {
      return false;
    }
    int kMin = 0, kMax = 0;
    if (period) {
      double periodD = Approx(period);
      if (!std::isfinite(periodD) || periodD <= 0.0) {
        return false;
      }
      /* x = (target + period*k - b) / a is in the window for k between k1
       * and k2. The window can be very large (or infinite): only keep the
       * periods closest to zero. */
      double lowX = std::max(context->windowMin, -1e9);
      double highX = std::min(context->windowMax, 1e9);
      double k1 = (lowX * ad + bd - target) / periodD;
      double k2 = (highX * ad + bd - target) / periodD;
      double kLow = std::min(k1, k2), kHigh = std::max(k1, k2);
      kMin = static_cast<int>(std::ceil(kLow - 1e-9));
      kMax = static_cast<int>(std::floor(kHigh + 1e-9));
      int kZero = static_cast<int>(std::round((bd - target) / periodD));
      if (kMax - kMin > 2 * k_maxPeriodsPerBranch) {
        kMin = std::max(kMin, kZero - k_maxPeriodsPerBranch);
        kMax = std::min(kMax, kZero + k_maxPeriodsPerBranch);
      }
      context->incomplete = true;
      context->usesWindow = true;
    }
    for (int k = kMin; k <= kMax; k++) {
      if (list->numberOfChildren() >= k_maxCandidates) {
        break;
      }
      TreeRef kTree = Integer::Push(k);
      TreeRef sTree = Integer::Push(s);
      TreeRef x = PatternMatching::CreateReduce(
          KMult(KPow(KA, -1_e),
                KAdd(KMult(KB, KC), KD, KMult(KE, KF), KMult(-1_e, KG))),
          {.KA = a,
           .KB = sTree,
           .KC = v,
           .KD = get(shift),
           .KE = kTree,
           .KF = get(period),
           .KG = b});
      NAry::AddChild(list, x);
    }
    return true;
  }
  if (period) {
    return false;
  }
  // g is not affine: solve g(x) = s*v + shift recursively
  TreeRef sTree = Integer::Push(s);
  TreeRef equation = PatternMatching::CreateReduce(
      KAdd(KA, KMult(-1_e, KB, KC), KMult(-1_e, KD)),
      {.KA = g, .KB = sTree, .KC = v, .KD = get(shift)});
  TreeRef solutions = Solve(equation, context, depth + 1);
  if (!solutions) {
    return false;
  }
  for (int i = solutions->numberOfChildren() - 1; i >= 0; i--) {
    NAry::AddChild(list, solutions->child(i)->cloneTree());
  }
  return true;
}

enum class Kind { Exp, Ln, Cos, Sin, Tan };

/* Strategy for kernels exp(a*x+b), ln(g), cos(g), sin(g) or tan(g).
 * On success the result is the only tree pushed. */
static TreeRef SolveWithKernels(const Tree* f, const Tree* unknown,
                                Kind kind, Context* context, int depth) {
  const Tree* mark = StackTop();
  TreeRef result = List::PushEmpty();
  Variables::Variable y(1, Variables::GetComplexProperties(unknown));
  const Tree* yTree = y;

  // Collect kernels
  const Tree* kernels[k_maxKernels];
  int numberOfKernels = 0;
  bool hasSin = false, hasCos = false;
  for (const Tree* n : f->selfAndDescendants()) {
    bool match = false;
    switch (kind) {
      case Kind::Exp:
        match = n->isExp();
        break;
      case Kind::Ln:
        match = n->isLn();
        break;
      case Kind::Cos:
        match = n->isTrig() && Integer::Is<int>(n->child(1)) &&
                Integer::Handler(n->child(1)).to<int>() == 0;
        break;
      case Kind::Sin:
        match = n->isTrig() && Integer::Is<int>(n->child(1)) &&
                Integer::Handler(n->child(1)).to<int>() == 1;
        break;
      case Kind::Tan:
        match = n->isTrig();
        break;
    }
    if (!match || !DependsOnUnknown(n)) {
      continue;
    }
    if (kind == Kind::Tan) {
      if (Integer::Handler(n->child(1)).to<int>() == 0) {
        hasCos = true;
      } else {
        hasSin = true;
      }
    }
    bool known = false;
    for (int i = 0; i < numberOfKernels; i++) {
      if (kernels[i]->treeIsIdenticalTo(n)) {
        known = true;
      }
    }
    if (!known) {
      if (numberOfKernels == k_maxKernels) {
        SharedTreeStack->dropBlocksFrom(mark);
        return TreeRef();
      }
      kernels[numberOfKernels++] = n;
    }
  }
  if (numberOfKernels == 0 ||
      (kind == Kind::Tan && !(hasSin && hasCos))) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }

  TreeRef polynomial;
  // Argument g of the kernel (K = fn(g)) and base for exp kernels
  const Tree* argument = kernels[0]->child(0);
  TreeRef expBase;  // a0*x for exponential kernels
  bool divided = false;

  if (kind == Kind::Exp && numberOfKernels > 1) {
    TreeRef a[k_maxKernels], b[k_maxKernels];
    for (int i = 0; i < numberOfKernels; i++) {
      if (!GetAffine(kernels[i]->child(0), unknown, &a[i], &b[i])) {
        SharedTreeStack->dropBlocksFrom(mark);
        return TreeRef();
      }
    }
    // Find a0 such that every a_i/a0 is an integer
    int ratios[k_maxKernels];
    int chosen = -1;
    for (int i0 = 0; i0 < numberOfKernels && chosen < 0; i0++) {
      bool ok = true;
      for (int j = 0; j < numberOfKernels && ok; j++) {
        double ratio = Approx(a[j]) / Approx(a[i0]);
        ok = std::isfinite(ratio) && std::fabs(ratio) < 1000.0 &&
             std::round(ratio) != 0.0 &&
             std::fabs(ratio - std::round(ratio)) < 1e-9;
        if (ok) {
          ratios[j] = static_cast<int>(std::round(ratio));
        }
      }
      if (ok) {
        chosen = i0;
      }
    }
    if (chosen < 0) {
      SharedTreeStack->dropBlocksFrom(mark);
      return TreeRef();
    }
    expBase = PatternMatching::CreateReduce(KMult(KA, KB),
                                            {.KA = a[chosen], .KB = unknown});
    polynomial = CloneAndReplace(f, [&](const Tree* n) -> Tree* {
      for (int j = 0; j < numberOfKernels; j++) {
        if (n->treeIsIdenticalTo(kernels[j])) {
          TreeRef r = Integer::Push(ratios[j]);
          return PatternMatching::CreateReduce(
              KMult(KExp(KA), KPow(KB, KC)),
              {.KA = b[j], .KB = yTree, .KC = r});
        }
      }
      return nullptr;
    });
  } else if (kind == Kind::Tan) {
    // All the trigonometric functions must have the same argument
    for (const Tree* n : f->selfAndDescendants()) {
      if (n->isTrig() && DependsOnUnknown(n) &&
          !n->child(0)->treeIsIdenticalTo(argument)) {
        SharedTreeStack->dropBlocksFrom(mark);
        return TreeRef();
      }
    }
    TreeRef cosine = PatternMatching::CreateReduce(KTrig(KA, 0_e),
                                                   {.KA = argument});
    // sin(g) -> y*cos(g)
    TreeRef substituted = CloneAndReplace(f, [&](const Tree* n) -> Tree* {
      if (n->isTrig() && DependsOnUnknown(n) &&
          Integer::Handler(n->child(1)).to<int>() == 1) {
        return PatternMatching::CreateReduce(KMult(KA, KB),
                                             {.KA = yTree, .KB = cosine});
      }
      return nullptr;
    });
    SystematicReduction::DeepReduce(substituted);
    Dependency::DeepRemoveUselessDependencies(substituted);
    TreeRef main = Dependency::SafeMain(substituted)->cloneTree();
    // Try to get rid of the remaining powers of cos(g)
    static constexpr int powers[] = {0, -1, -2, 1, 2};
    for (int p : powers) {
      TreeRef candidate = main;
      if (p != 0) {
        TreeRef pTree = Integer::Push(p);
        candidate = PatternMatching::CreateReduce(
            KMult(KA, KPow(KB, KC)), {.KA = main, .KB = cosine, .KC = pTree});
        AdvancedReduction::DeepExpandAlgebraic(candidate);
        Dependency::DeepRemoveUselessDependencies(candidate);
        candidate = Dependency::SafeMain(candidate)->cloneTree();
      }
      if (!DependsOnUnknown(candidate)) {
        polynomial = candidate;
        divided = p < 0;
        break;
      }
    }
    if (!polynomial) {
      SharedTreeStack->dropBlocksFrom(mark);
      return TreeRef();
    }
  } else {
    // Single kernel
    if (numberOfKernels != 1) {
      SharedTreeStack->dropBlocksFrom(mark);
      return TreeRef();
    }
    polynomial = CloneAndReplace(f, [&](const Tree* n) -> Tree* {
      return n->treeIsIdenticalTo(kernels[0]) ? yTree->cloneTree() : nullptr;
    });
  }
  if (DependsOnUnknown(polynomial)) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  polynomial = ClearNegativePowers(polynomial, yTree);
  TreeRef roots = RealRootsOfPolynomial(polynomial, yTree);
  if (!roots) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }

  TreeRef twoPi = PatternMatching::CreateReduce(KMult(2_e, π_e));
  TreeRef pi = (π_e)->cloneTree();
  bool ok = true;
  auto addCosinusBranches = [&](const Tree* root, int type, const Tree* g) {
    double yd = Approx(root);
    if (!(std::fabs(yd) <= 1.0 + 1e-12)) {
      return true;  // no real solution
    }
    TreeRef v = type == 0
                    ? TreeRef(PatternMatching::CreateReduce(
                          KATrig(KA, 0_e), {.KA = root}))
                    : TreeRef(PatternMatching::CreateReduce(
                          KATrig(KA, 1_e), {.KA = root}));
    if (type == 0) {
      return SolveForArgument(result, g, unknown, v, 1, TreeRef(), twoPi, context,
                              depth) &&
             SolveForArgument(result, g, unknown, v, -1, TreeRef(), twoPi,
                              context, depth);
    }
    return SolveForArgument(result, g, unknown, v, 1, TreeRef(), twoPi, context,
                            depth) &&
           SolveForArgument(result, g, unknown, v, -1, pi, twoPi, context,
                            depth);
  };
  for (int i = 0; i < roots->numberOfChildren() && ok; i++) {
    const Tree* root = roots->child(i);
    switch (kind) {
      case Kind::Exp: {
        if (!(Approx(root) > 0.0)) {
          break;
        }
        TreeRef v = PatternMatching::CreateReduce(KLn(KA), {.KA = root});
        ok = SolveForArgument(result, expBase ? static_cast<const Tree*>(
                                                   static_cast<Tree*>(expBase))
                                              : argument,
                              unknown, v, 1, TreeRef(), TreeRef(),
                              context, depth);
        break;
      }
      case Kind::Ln: {
        TreeRef v = PatternMatching::CreateReduce(KExp(KA), {.KA = root});
        ok = SolveForArgument(result, argument, unknown, v, 1, TreeRef(), TreeRef(),
                              context, depth);
        break;
      }
      case Kind::Cos:
        ok = addCosinusBranches(root, 0, argument);
        break;
      case Kind::Sin:
        ok = addCosinusBranches(root, 1, argument);
        break;
      case Kind::Tan: {
        TreeRef v =
            PatternMatching::CreateReduce(KATanRad(KA), {.KA = root});
        ok = SolveForArgument(result, argument, unknown, v, 1, TreeRef(), pi,
                              context, depth);
        break;
      }
    }
  }
  if (ok && divided) {
    // cos(g) = 0 solutions were lost by the division
    TreeRef zeroTree = (0_e)->cloneTree();
    ok = addCosinusBranches(zeroTree, 0, argument);
  }
  if (!ok) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  SharedTreeStack->dropBlocksFrom(result->nextTree());
  return result;
}

static int Gcd(int a, int b) {
  a = a < 0 ? -a : a;
  b = b < 0 ? -b : b;
  while (b != 0) {
    int t = a % b;
    a = b;
    b = t;
  }
  return a;
}

/* Strategy for polynomials in x^(p/q): substitute y = x^g where g is the gcd of
 * all the (rational) exponents of the unknown. */
static TreeRef SolveWithPowers(const Tree* f, const Tree* unknown,
                               Context* context, int depth) {
  const Tree* mark = StackTop();
  int numerator = 0, denominator = 1;  // g = numerator/denominator
  int numberOfUnknowns = 0, numberOfPowers = 0;
  for (const Tree* n : f->selfAndDescendants()) {
    if (IsUnknown(n)) {
      numberOfUnknowns++;
    }
    if (!(n->isPow() || n->isPowReal()) || !DependsOnUnknown(n)) {
      continue;
    }
    if (!IsUnknown(n->child(0)) || !n->child(1)->isRational()) {
      return TreeRef();
    }
    numberOfPowers++;
    int p = Rational::Numerator(n->child(1)).to<int>();
    int q = Rational::Denominator(n->child(1)).to<int>();
    // gcd(p1/q1, p2/q2) = gcd(p1, p2) / lcm(q1, q2)
    int lcm = denominator / Gcd(denominator, q) * q;
    numerator = Gcd(numerator * (lcm / denominator), p * (lcm / q));
    denominator = lcm;
  }
  if (numberOfUnknowns > numberOfPowers) {
    // Bare occurrences of x have exponent 1
    int lcm = denominator;
    numerator = Gcd(numerator, denominator);
    denominator = lcm;
  }
  if (numerator == 0 || (numerator == denominator)) {
    return TreeRef();
  }
  int g = Gcd(numerator, denominator);
  numerator /= g;
  denominator /= g;
  if (numerator == denominator) {
    return TreeRef();
  }
  TreeRef result = List::PushEmpty();
  Variables::Variable y(1, Variables::GetComplexProperties(unknown));
  const Tree* yTree = y;
  TreeRef gTree = Rational::Push(IntegerHandler(numerator),
                                 IntegerHandler(denominator));
  TreeRef polynomial = CloneAndReplace(f, [&](const Tree* n) -> Tree* {
    if ((n->isPow() || n->isPowReal()) && IsUnknown(n->child(0))) {
      return PatternMatching::CreateReduce(
          KPow(KA, KMult(KB, KPow(KC, -1_e))),
          {.KA = yTree, .KB = n->child(1), .KC = gTree});
    }
    if (IsUnknown(n)) {
      return PatternMatching::CreateReduce(
          KPow(KA, KPow(KB, -1_e)), {.KA = yTree, .KB = gTree});
    }
    return nullptr;
  });
  if (DependsOnUnknown(polynomial)) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  polynomial = ClearNegativePowers(polynomial, yTree);
  TreeRef roots = RealRootsOfPolynomial(polynomial, yTree);
  if (!roots) {
    SharedTreeStack->dropBlocksFrom(mark);
    return TreeRef();
  }
  /* Invert y = x^g, with g = p/q. Both signs are generated for |y|^(q/p), the
   * wrong ones are removed by the final numerical check. */
  TreeRef inverse = PatternMatching::CreateReduce(
      KPow(KA, -1_e), {.KA = gTree});
  for (int i = 0; i < roots->numberOfChildren(); i++) {
    const Tree* root = roots->child(i);
    double yd = Approx(root);
    if (yd == 0.0) {
      NAry::AddChild(result, (0_e)->cloneTree());
      continue;
    }
    if (denominator != 1 && numerator == 1) {
      // x = y^(1/g) with 1/g integer
      NAry::AddChild(result, PatternMatching::CreateReduce(
                                 KPow(KA, KB), {.KA = root, .KB = inverse}));
      continue;
    }
    TreeRef base = yd > 0 ? TreeRef(root->cloneTree())
                          : TreeRef(PatternMatching::CreateReduce(
                                KMult(-1_e, KA), {.KA = root}));
    TreeRef positive = PatternMatching::CreateReduce(
        KPow(KA, KB), {.KA = base, .KB = inverse});
    NAry::AddChild(result, PatternMatching::CreateReduce(
                               KMult(-1_e, KA), {.KA = positive}));
    NAry::AddChild(result, positive->cloneTree());
  }
  (void)context;
  (void)depth;
  SharedTreeStack->dropBlocksFrom(result->nextTree());
  return result;
}

// Solve f(x) = 0 where f has no dependency. Push a list of candidates.
static TreeRef Solve(const Tree* f, Context* context, int depth) {
  if (depth > k_maxDepth) {
    return TreeRef();
  }
  const Tree* unknown = FindUnknown(f);
  if (!unknown) {
    return TreeRef();
  }
  if (f->isMult()) {
    // A product is null if one of its factors is
    const Tree* mark = StackTop();
    TreeRef result = List::PushEmpty();
    for (int i = 0; i < f->numberOfChildren(); i++) {
      const Tree* factor = f->child(i);
      if (!DependsOnUnknown(factor)) {
        continue;
      }
      if (factor->isPow() && factor->child(1)->isRational() &&
          Approx(factor->child(1)) < 0.0) {
        continue;  // denominator
      }
      if (IsUnknown(factor) ||
          ((factor->isPow() || factor->isPowReal()) &&
           IsUnknown(factor->child(0)) && factor->child(1)->isRational() &&
           Approx(factor->child(1)) > 0.0)) {
        NAry::AddChild(result, (0_e)->cloneTree());
        continue;
      }
      TreeRef sub = Solve(factor, context, depth);
      if (!sub) {
        SharedTreeStack->dropBlocksFrom(mark);
        return TreeRef();
      }
      for (int j = sub->numberOfChildren() - 1; j >= 0; j--) {
        NAry::AddChild(result, sub->child(j)->cloneTree());
      }
    }
    SharedTreeStack->dropBlocksFrom(result->nextTree());
    return result;
  }
  /* c^g(x) with c independent of x is exp(ln(c)*g(x)) */
  bool hasExponentialPower = false;
  for (const Tree* n : f->selfAndDescendants()) {
    if ((n->isPow() || n->isPowReal()) && !DependsOnUnknown(n->child(0)) &&
        DependsOnUnknown(n->child(1))) {
      hasExponentialPower = true;
    }
  }
  if (hasExponentialPower) {
    TreeRef converted = CloneAndReplace(f, [](const Tree* n) -> Tree* {
      if ((n->isPow() || n->isPowReal()) && !DependsOnUnknown(n->child(0)) &&
          DependsOnUnknown(n->child(1))) {
        return PatternMatching::CreateReduce(
            KExp(KMult(KLn(KA), KB)), {.KA = n->child(0), .KB = n->child(1)});
      }
      return nullptr;
    });
    TreeRef converted_result = Solve(converted, context, depth);
    if (converted_result) {
      converted->removeTree();
      return converted_result;
    }
    converted->removeTree();
    return TreeRef();
  }
  TreeRef result = SolveWithPowers(f, unknown, context, depth);
  if (result) {
    return result;
  }
  for (Kind kind :
       {Kind::Tan, Kind::Exp, Kind::Cos, Kind::Sin, Kind::Ln}) {
    result = SolveWithKernels(f, unknown, kind, context, depth);
    if (result) {
      return result;
    }
  }
  return TreeRef();
}

}  // namespace Transcendental

namespace Transcendental {
struct Candidate {
  double value;
  int index;
};

// Insertion sort (no std::sort on the device), by |value| or by value
static void SortCandidates(Candidate* candidates, int n, bool byMagnitude) {
  auto key = [&](const Candidate& c) {
    return byMagnitude ? (c.value < 0 ? -c.value : c.value) : c.value;
  };
  for (int i = 1; i < n; i++) {
    Candidate current = candidates[i];
    int j = i - 1;
    while (j >= 0 && key(candidates[j]) > key(current)) {
      candidates[j + 1] = candidates[j];
      j--;
    }
    candidates[j + 1] = current;
  }
}
}  // namespace Transcendental

/* Try to solve exactly an equation that is not a polynomial. Solutions are
 * checked numerically in the original equation. */
static SolverResult SolveTranscendental(
    const Tree* simplifiedEquationList,
    const EquationMetadata& equationMetadata, Range1D<double> solvingWindow) {
  SolutionMetadata solutionMetadata{
      .solvingMethod = SolvingMethod::TranscendentalMonovariable,
      .solutionType = SolutionType::Exact,
  };
  SolverResult failure{.error = Error::RequireApproximateSolution,
                       .equationMetadata = equationMetadata,
                       .solutionMetadata = solutionMetadata};
  /* Without symbolic computation, keep the approximate solver (with its
   * interval selection). */
  if (!CAS::Enabled() || equationMetadata.unknownVariables.size() != 1) {
    return failure;
  }
  const Tree* mark = Transcendental::StackTop();
  const Tree* equation = simplifiedEquationList->child(0);
  Transcendental::Context context;
  context.windowMin = solvingWindow.min();
  context.windowMax = solvingWindow.max();
  context.incomplete = equationMetadata.complexFormat != ComplexFormat::Real;
  TreeRef main = Dependency::SafeMain(equation)->cloneTree();
  TreeRef candidates = Transcendental::Solve(main, &context, 0);
  if (!candidates) {
    SharedTreeStack->dropBlocksFrom(mark);
    return failure;
  }

  // Check the candidates in the original equation (with its dependencies)
  TreeRef prepared = equation->cloneTree();
  Approximation::PrepareFunctionForApproximation(
      prepared, equationMetadata.unknownVariables[0].data(), true);
  auto evaluate = [&](double x) {
    return Approximation::To<double>(
        prepared, x,
        Approximation::Parameters{
            .policy = {.optimize = true},
            .expressionParameters = Approximation::Prepared{}});
  };
  using Transcendental::Candidate;
  using Transcendental::SortCandidates;
  Candidate valid[Transcendental::k_maxCandidates];
  int numberOfValid = 0;
  for (int i = 0; i < candidates->numberOfChildren() &&
                  numberOfValid < Transcendental::k_maxCandidates;
       i++) {
    double x = Transcendental::Approx(candidates->child(i));
    if (!std::isfinite(x)) {
      continue;
    }
    double residual = std::fabs(evaluate(x));
    double delta = 1e-6 * std::max(1.0, std::fabs(x));
    double slope = std::fabs(evaluate(x + delta) - evaluate(x));
    if (!std::isfinite(residual) ||
        !(residual <= 1e-9 || residual <= 1e-3 * slope)) {
      continue;
    }
    bool duplicate = false;
    for (int j = 0; j < numberOfValid; j++) {
      if (std::fabs(valid[j].value - x) <= 1e-9 * std::max(1.0, std::fabs(x))) {
        duplicate = true;
      }
    }
    if (!duplicate) {
      valid[numberOfValid++] = {x, i};
    }
  }
  if (numberOfValid == 0 &&
      equationMetadata.complexFormat != ComplexFormat::Real) {
    SharedTreeStack->dropBlocksFrom(mark);
    return failure;
  }
  if (numberOfValid > Transcendental::k_maxSolutions) {
    // Keep the solutions closest to zero
    SortCandidates(valid, numberOfValid, true);
    numberOfValid = Transcendental::k_maxSolutions;
    context.incomplete = true;
  }
  SortCandidates(valid, numberOfValid, false);

  TreeRef solutions = List::PushEmpty();
  for (int i = 0; i < numberOfValid; i++) {
    TreeRef solution = candidates->child(valid[i].index)->cloneTree();
    Simplification::ReduceSystem(solution, ReductionPolicy{.advanced = true});
    NAry::AddChild(solutions, solution);
  }
  // Remove the temporary trees below the result
  prepared->removeTree();
  candidates->removeTree();
  main->removeTree();
  solutionMetadata.incompleteSolutions = context.incomplete;
  if (context.usesWindow) {
    solutionMetadata.solvingRange = solvingWindow;
  }
  return {.exactSolutionList = solutions,
          .equationMetadata = equationMetadata,
          .solutionMetadata = solutionMetadata};
}
#endif

SolverResult ExactSolveAdaptive(
    const Tree* equationList,
    const SimplificationParameters& simplificationParameters,
    Range1D<double> solvingWindow) {
  // Try solving while using user variables
  SolverResult firstResult =
      ExactSolve(equationList, simplificationParameters, false, solvingWindow);

  Error firstError = firstResult.error;
  size_t nDefinedVariables =
      firstResult.equationMetadata.definedVariables.size();

  /* Retry with overridden variables if:
   *     - There are variables to override (nDefinedVariables > 0)
   * AND -    There is no error but no solution was found
   *       OR The equation is undefined or non real or unhandled
   *
   * For every other errors, overriding the variables shouldn't change
   * anything.
   */
  bool retryWithOverridenVariables =
      nDefinedVariables > 0 &&
      ((firstError == Error::NoError &&
        firstResult.exactSolutionList->numberOfChildren() == 0) ||
       firstError == Error::EquationUndefined ||
       firstError == Error::EquationNonReal ||
       firstError == Error::EquationUnhandled);

  if (!retryWithOverridenVariables) {
    return firstResult;
  }

  // Try solving while overriding user variables
  SolverResult secondResult =
      ExactSolve(equationList, simplificationParameters, true, solvingWindow);
  Error secondError = secondResult.error;

  if (firstError == Error::NoError && secondError != Error::NoError &&
      secondError != Error::RequireApproximateSolution) {
    assert(!secondResult.exactSolutionList &&
           !secondResult.approximateSolutionList &&
           firstResult.exactSolutionList);
    // Use the first result empty solution list
    return firstResult;
  }

  if (firstResult.exactSolutionList) {
    firstResult.exactSolutionList->removeTree();
  }
  if (firstResult.approximateSolutionList) {
    firstResult.approximateSolutionList->removeTree();
  }

  return secondResult;
}

SolverResult ExactSolve(
    const Tree* equationList,
    const SimplificationParameters& simplificationParameters,
    bool overrideDefinedVariables, Range1D<double> solvingWindow) {
  // Step 1. Analyze the equations
  PreprocessingResult preprocessingResult = PreprocessEquationList(
      equationList, simplificationParameters,
      overrideDefinedVariables
          ? UnknownSelectionStrategy::AllSymbols
          : UnknownSelectionStrategy::OnlyUndefinedSymbols);

  return ExactSolvePreprocessed(preprocessingResult, simplificationParameters,
                                solvingWindow);
}

SolverResult ExactSolvePreprocessed(
    PreprocessingResult preprocessingResult,
    const SimplificationParameters& simplificationParameters,
    Range1D<double> solvingWindow) {
  Tree* reducedEquationList = preprocessingResult.reducedEquationList;
  EquationMetadata equationMetadata = preprocessingResult.equationMetadata;

  BeautificationParameters beautificationParameters =
      ToBeautificationParameters(simplificationParameters);
#if POINCARE_COMPLEX
  beautificationParameters.user.complexFormat =
      preprocessingResult.equationMetadata.complexFormat;
#endif

  if (preprocessingResult.error != Error::NoError) {
    /* If the analysis failed, return an empty solution list */
    assert(reducedEquationList == nullptr);
    return {
        .error = preprocessingResult.error,
        .equationMetadata = equationMetadata,
    };
  }
  assert(!preprocessingResult.dimension.isNone());

  // Step 2. Solve the equations

  // Step 2.1. Try with linear system solving
  SolverResult result =
      SolveLinearSystem(reducedEquationList, equationMetadata,
                        beautificationParameters.user.context);

#if POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE > 1
  // Step 2.2. Try with polynomial solving
  if (result.error == Error::NonLinearSystem &&
      equationMetadata.unknownVariables.size() <= 1 &&
      reducedEquationList->numberOfChildren() <= 1) {
    assert(!result.exactSolutionList && !result.approximateSolutionList);
    result = SolvePolynomial(reducedEquationList, equationMetadata);
    if (result.error == Error::RequireApproximateSolution) {
      // Try to find exact solutions of some non-polynomial equations
      result = SolveTranscendental(reducedEquationList, equationMetadata,
                                   solvingWindow);
    }

    if (result.error == Error::NoError) {
      assert(result.solutionMetadata.degree <=
             POINCARE_POLYNOMIAL_SOLVER_MAX_DEGREE);

      /* Remove non real solutions of a polynomial if the equation was
       * projected with a "Real" Complex format */
      Tree* solutionList = result.exactSolutionList;
      assert(solutionList->isList());
      if (beautificationParameters.user.complexFormat == ComplexFormat::Real) {
        for (int i = solutionList->numberOfChildren() - 1; i >= 0; i--) {
          if (!PropertiesOfTreeOrApproximation(solutionList->child(i))
                   .isReal()) {
            NAry::RemoveChildAtIndex(solutionList, i);
          }
        }
      }
    }
  }
#endif

  reducedEquationList->removeTree();

  // Step 3. Handle the result

  if (result.error == Error::NonLinearSystem ||
      result.error == Error::RequireApproximateSolution ||
      !result.exactSolutionList) {
    // TODO: Handle GeneralMonovariable solving.
    if (result.exactSolutionList) {
      result.exactSolutionList->removeTree();
    }
    // Reset solution metadata
    result.solutionMetadata = {};
    return result;
  }

  /* Approximate */

  if (result.solutionMetadata.solutionType != SolutionType::Formal) {
    result.approximateSolutionList = Approximation::To<Tree*>(
        result.exactSolutionList, FloatPrecision::Double,
        Approximation::Parameters{
            .policy = {.optimize = true},
            .expressionParameters =
                Approximation::SystemExpressionPolicy{.prepare = true}});
  }

  /* Beautify result */

  // Beautify exact solutions
  assert(result.exactSolutionList);
  Simplification::BeautifyReduced(result.exactSolutionList,
                                  beautificationParameters,
                                  preprocessingResult.dimension);

  // Beautify approximate solutions
  if (result.approximateSolutionList) {
    // Advanced reduction is only needed to beautify in polar format
    beautificationParameters.reductionPolicy.advanced =
        beautificationParameters.user.complexFormat == ComplexFormat::Polar;
    Simplification::BeautifyReduced(result.approximateSolutionList,
                                    beautificationParameters,
                                    preprocessingResult.dimension);
  }

  return result;
}

template <typename T>
static Coordinate2D<T> evaluator(T t, const void* model) {
  const Tree* e = reinterpret_cast<const Tree*>(model);
  return Coordinate2D<T>(
      t, Approximation::To<T>(
             e, t,
             Approximation::Parameters{
                 .policy = {.optimize = true},
                 .expressionParameters = Approximation::Prepared{}}));
}

SolverResult ApproximateSolve(
    const Tree* equationList,
    const SimplificationParameters& simplificationParameters,
    Range1D<double> range, size_t maxNumberOfSolutions) {
  assert(equationList->isList());

  if (equationList->numberOfChildren() > 1) {
    return {.error = Error::EquationUnhandled};
  }

  // Step 1. Analyze the equations
  PreprocessingResult preprocessingResult =
      PreprocessEquationList(equationList, simplificationParameters,
                             UnknownSelectionStrategy::MaxOneSymbol);

  Tree* reducedEquationList = preprocessingResult.reducedEquationList;
  EquationMetadata equationMetadata = preprocessingResult.equationMetadata;

  if (preprocessingResult.error != Error::NoError) {
    assert(reducedEquationList == nullptr);
    return {
        .error = preprocessingResult.error,
        .equationMetadata = equationMetadata,
    };
  }
  assert(!preprocessingResult.dimension.isNone());

  SolutionMetadata solutionMetadata{
      .solvingMethod = SolvingMethod::GeneralMonovariable,
      .solutionType = SolutionType::Approximate,
  };

  assert(reducedEquationList->isList() &&
         reducedEquationList->numberOfChildren() == 1);
  Tree* preparedEquation = reducedEquationList->child(0);

  assert(equationMetadata.unknownVariables.size() == 1);
  Approximation::PrepareFunctionForApproximation(
      preparedEquation, equationMetadata.unknownVariables[0].data(), true);

  // Step 2. Compute the solving range if not provided
  if (range.isNan()) {
    /* Interval search is done in float to gain some time, since precision
     * does not matter as much as for the actual solve. The computed interval
     * is stretched and converted to double because the actual solver works on
     * double. */
    constexpr float k_maxFloatForAutoApproximateSolvingRange = 1e15f;
    // TODO: factor with InteractiveCurveViewRange::NormalYXRatio();
    constexpr float k_yxRatio = 3.06f / 5.76f;
    Zoom zoom(k_yxRatio, k_maxFloatForAutoApproximateSolvingRange);
    zoom.setMaxPointsOneSide(maxNumberOfSolutions, maxNumberOfSolutions / 2);
    const void* model = static_cast<const void*>(preparedEquation);
    bool finiteNumberOfSolutions = true;
    bool didFitRoots =
        zoom.fitRoots(evaluator<float>, model, Range1D<float>(), false,
                      evaluator<double>, &finiteNumberOfSolutions);
    Range1D<float> finalRange = *(zoom.range(RangePolicy::Sane).x());
    if (didFitRoots) {
      /* The range was computed from the solution found with a solver in float.
       * We need to strech the range in case it does not cover the solution
       * found with a solver in double. */
      constexpr static float k_securityMarginCoef = 1 / 10.0;
      float securityMargin =
          std::max(std::abs(finalRange.max()), std::abs(finalRange.min())) *
          k_securityMarginCoef;
      finalRange.stretchEachBoundBy(securityMargin,
                                    k_maxFloatForAutoApproximateSolvingRange);
    }

    range = Range1D<double>(finalRange.min(), finalRange.max());
    if (!finiteNumberOfSolutions) {
      /* When there are more than k_maxNumberOfApproximateSolutions on one side
       * of 0, the zoom is setting the interval to have a maximum of 5 solutions
       * left of 0 and 5 solutions right of zero. This means that sometimes, for
       * a function like `piecewise(1, x<0; cos(x), x >= 0)`, only 5 solutions
       * will be displayed. We still want to notify the user that more solutions
       * exist.
       */
      solutionMetadata.incompleteSolutions = true;
    }
  }

  // Step 3. Compute the solutions
  assert(range.isValid());
  solutionMetadata.solvingRange = range;
  RootSolver solver = RootSolver(range.min(), range.max(), preparedEquation);
  solver.stretch();

  TreeRef resultList = List::PushEmpty();

  for (size_t i = 0; i <= maxNumberOfSolutions; i++) {
    double root = solver.next().x;
    if (root < range.min()) {
      i--;
      continue;
    } else if (root > range.max()) {
      root = NAN;
    }

    if (i == maxNumberOfSolutions) {
      solutionMetadata.incompleteSolutions = true;
    } else {
      if (std::isnan(root)) {
        break;
      }
      if (std::isfinite(root)) {
        NAry::AddChild(resultList, SharedTreeStack->pushFloat(root));
      }
    }
  }

  reducedEquationList->removeTree();
  // exactSolutionList is nullptr
  return {.approximateSolutionList = resultList,
          .equationMetadata = equationMetadata,
          .solutionMetadata = solutionMetadata};
}

SingularitySolverResult ExactSolveFindSingularities(
    const Tree* function, const UserParameters& userParameters) {
  // Step 1: Check format and reduce
  assert(Dimension::IsNonListScalar(function));
  Tree* reducedFunction = function->cloneTree();
  Simplification::ProjectAndReduce(
      reducedFunction,
      SimplificationParameters{
          .user = userParameters,
          .reductionPolicy = {.target = ReductionTarget::System,
                              .advanced = false}});

  // Step 1. Identify a known form of function with singularities
  PatternMatching::Context matchesContext;
  // If f is in a dependency, match only with the main expression
  const Tree* mainFunction = Dependency::SafeMain(reducedFunction);
  if (!(PatternMatching::Match(mainFunction, KMult(KB_s, KLn(KAbs(KA)), KC_s),
                               &matchesContext) ||
        PatternMatching::Match(mainFunction, KMult(KB_s, KLn(KA), KC_s),
                               &matchesContext) ||
        // Idea: KPow(KA, -1_e) could be KPow(KA, KD) with KD negative
        PatternMatching::Match(mainFunction, KMult(KB_s, KPow(KA, -1_e), KC_s),
                               &matchesContext))) {
    reducedFunction->removeTree();
    // Not possible to perform exact singularity detection
    return SingularitySolverResult{
        .exactSolutionList = SharedTreeStack->pushList(0),
        .error = Error::EquationUnhandled};
  }
  const Tree* functionWithRoots = matchesContext.getTree(KA);

  // Step 2. Find real roots in KA

  // Only look for real roots
  EquationMetadata equationMetadata =
      EquationMetadata{.complexFormat = ComplexFormat::Real};
  // The linear and polynomial solvers require a list as input
  Tree* solverInput = SharedTreeStack->pushList(1);
  functionWithRoots->cloneTree();
  /* Push one unknown variable to fit the linear / polynomial solver format.
   * In the singularity solver variables are already projected, so the name of
   * the unknown variable doesn't matter */
  equationMetadata.unknownVariables.push("x");

  // Step 2.1. Try with linear system solving
  SolverResult result =
      SolveLinearSystem(solverInput, equationMetadata, k_emptySymbolContext);

  // Step 2.2. Try with polynomial solving
  if (result.error == Error::NonLinearSystem) {
    result = SolvePolynomial(solverInput, equationMetadata);
    if (result.error == Error::NoError) {
      // Remove discriminant from solution list (last element)
      assert(result.exactSolutionList->isList());
      NAry::RemoveChildAtIndex(
          result.exactSolutionList,
          result.exactSolutionList->numberOfChildren() - 1);
      // Remove non real solutions
      for (int i = result.exactSolutionList->numberOfChildren() - 1; i >= 0;
           i--) {
        if (!PropertiesOfTreeOrApproximation(result.exactSolutionList->child(i))
                 .isReal()) {
          NAry::RemoveChildAtIndex(result.exactSolutionList, i);
        }
      }
    }
  }

  solverInput->removeTree();
  reducedFunction->removeTree();

  // Step 3. Post-process the result
  if (result.error != Error::NoError) {
    assert(!result.exactSolutionList);
    result.exactSolutionList = SharedTreeStack->pushList(0);
  } else {
    assert(result.exactSolutionList->isList());
  }
  return SingularitySolverResult{.exactSolutionList = result.exactSolutionList,
                                 .error = result.error};
}

}  // namespace Poincare::Internal::EquationSolver
