#pragma once

#include <poincare/user_expression.h>

#include "equation_solver.h"

namespace Poincare {

namespace EquationSolver {

// Similar to Poincare::Internal::EquationSolver::SolverResult
struct SolverResult {
  // List of exact solutions, or nullptr if no exact solution
  UserExpression exactSolutionList;
  // List of approximate solutions, or nullptr if no approximate solution
  UserExpression approximateSolutionList;
  Error error;
  SolutionMetadata solutionMetadata;
  EquationMetadata equationMetadata;
};

/* Will try to exact solve with overrideDefinedVariables = false
 * but will fallback on overrideDefinedVariables = true if it fails.
 * See Poincare::Internal::EquationSolver::ExactSolveAdaptive */
SolverResult ExactSolveAdaptive(
    const UserExpression& equationList,
    const SimplificationParameters& simplificationParameters,
    /* Window in which the solutions of periodic families (such as cos(x)=1/2)
     * are computed. */
    Range1D<double> solvingWindow = Range1D<double>(-10.0, 10.0));

// See Poincare::Internal::EquationSolver::ExactSolve
SolverResult ExactSolve(
    const UserExpression& equationList,
    const SimplificationParameters& simplificationParameters,
    bool overrideDefinedVariables = false);

/* If the range is (NaN, NaN), it will be automatically computed.
 * See Poincare::Internal::EquationSolver::ApproximateSolve */
SolverResult ApproximateSolve(
    const UserExpression& equationList,
    const SimplificationParameters& simplificationParameters,
    Range1D<double> range, size_t maxNumberOfSolutions);

}  // namespace EquationSolver
}  // namespace Poincare
