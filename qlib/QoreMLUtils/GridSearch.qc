# -*- mode: qore; indent-tabs-mode: nil -*-

/*  GridSearch.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! @see GridSearch
public namespace QoreMLUtils {

#! Exhaustive hyperparameter search with k-fold cross-validation
/** Evaluates every combination of parameters in a grid, scoring each with
    cross-validation, and returns the best-performing parameter set.

    @par Example:
    @code{.py}
%requires QoreMLUtils
%requires ml

# Define a model factory that creates and fits a Ridge model
code<object(hash<auto>, list<list<float>>, list<float>)> model_factory =
    object sub (hash<auto> params, list<list<float>> X_train, list<float> y_train) {
        ML::Ridge model(params);
        model.fitMatrix(X_train, y_train);
        return model;
    };

# Define a prediction extractor
code<list<float>(object, list<list<float>>)> predictor =
    list<float> sub (object model, list<list<float>> X_test) {
        list<float> predictions = map $1.prediction, cast<ML::Ridge>(model).predictMatrix(X_test);
        return predictions;
    };

GridSearch gs({
    "model_factory": model_factory,
    "predictor": predictor,
    "param_grid": {"alpha": (0.01, 0.1, 1.0, 10.0), "normalize": (True, False)},
    "scorer": \MLScoringUtils::r2Scorer(),
    "n_folds": 5,
    "seed": 42,
});

hash<auto> result = gs.fitMatrix(X, y);
printf("Best params: %y\n", result.best_params);
printf("Best score: %f\n", result.best_score);
    @endcode
*/
public class GridSearch {
    private {
        #! Closure that creates and fits a model: (hash params, list X_train, list y_train) -> object
        code<object (hash<auto>, list<list<float>>, list<float>)> model_factory;

        #! Closure that extracts predictions: (object model, list X_test) -> list<float>
        code<list<float> (object, list<list<float>>)> predictor;

        #! Hash mapping parameter names to lists of values to try
        hash<auto> param_grid;

        #! Closure that scores predictions: (list y_true, list y_pred) -> float
        code<float (list<float>, list<float>)> scorer;

        #! Number of cross-validation folds
        int n_folds;

        #! Whether to shuffle data before splitting
        bool shuffle;

        #! Random seed for reproducibility
        int seed;

        #! Whether to distribute samples by class across folds
        bool stratify;
    }

    #! Creates a GridSearch instance
    /** @param options a hash with the following keys:
        - \c model_factory (code): closure <tt>(hash params, list X_train, list y_train) -&gt; model</tt> that
          creates and fits a model with the given parameters on the training data
        - \c predictor (code): closure <tt>(object model, list X_test) -&gt; list</tt> that returns predictions
        - \c param_grid (hash): maps parameter names to lists of values, e.g.
          <tt>{"alpha": (0.01, 0.1, 1.0), "normalize": (True, False)}</tt>
        - \c scorer (code): closure <tt>(list y_true, list y_pred) -&gt; float</tt> where higher is better
        - \c n_folds (int): number of cross-validation folds (default: <tt>5</tt>)
        - \c shuffle (bool): whether to shuffle data before splitting (default: <tt>True</tt>)
        - \c seed (int): random seed for reproducibility (default: <tt>0</tt> = random)
        - \c stratify (bool): if <tt>True</tt>, distribute the samples of each class across folds
          in round-robin order (default: <tt>False</tt>)

        @throw GRID-SEARCH-ERROR if required options are missing or param_grid is empty
    */
    constructor(hash<auto> options) {
        if (!exists options.model_factory) {
            throw "GRID-SEARCH-ERROR", "missing required option 'model_factory'";
        }
        if (!exists options.predictor) {
            throw "GRID-SEARCH-ERROR", "missing required option 'predictor'";
        }
        if (!exists options.param_grid || !options.param_grid.size()) {
            throw "GRID-SEARCH-ERROR", "missing or empty 'param_grid'";
        }
        if (!exists options.scorer) {
            throw "GRID-SEARCH-ERROR", "missing required option 'scorer'";
        }
        model_factory = options.model_factory;
        predictor = options.predictor;
        param_grid = options.param_grid;
        scorer = options.scorer;
        n_folds = options.n_folds ?? 5;
        shuffle = options.shuffle ?? True;
        seed = options.seed ?? 0;
        stratify = options.stratify ?? False;
    }

    #! Runs grid search with matrix-format data
    /** @param X feature matrix (list of lists)
        @param y target vector (list of values)
        @return hash with:
        - \c best_params (hash): the parameter combination with the highest mean score
        - \c best_score (float): the mean cross-validated score of the best parameters
        - \c cv_results (list): list of hashes with \c params, \c mean_score, \c std_score,
          \c fold_scores for every parameter combination tested

        @throw GRID-SEARCH-ERROR if either input is empty, the row and target counts differ,
            or the grid yields no combinations
        @throw ML-CROSS-VALIDATOR-ERROR if ordinary cross-validation has fewer rows than folds
    */
    hash<auto> fitMatrix(list<list<float>> X, list<float> y) {
        if (!X.size() || !y.size()) {
            throw "GRID-SEARCH-ERROR", "empty training data";
        }
        if (X.size() != y.size()) {
            throw "GRID-SEARCH-ERROR",
                sprintf("X has %d rows but y has %d elements", X.size(), y.size());
        }

        # Generate all parameter combinations
        list<hash<auto>> combinations = cartesianProduct(param_grid);
        if (!combinations.size()) {
            throw "GRID-SEARCH-ERROR", "param_grid produced no combinations";
        }

        # Create cross-validation splits
        list<hash<auto>> folds;
        if (stratify) {
            folds = stratifiedSplit(y, n_folds, shuffle, seed);
        } else {
            ML::CrossValidator cv({"n_folds": n_folds, "shuffle": shuffle, "seed": seed});
            folds = cv.split(X.size());
        }

        # Evaluate each combination
        list<hash<auto>> cv_results();
        *hash<auto> best_params;
        float best_score;

        foreach hash<auto> params in (combinations) {
            list<float> fold_scores();

            foreach hash<auto> fold in (folds) {
                # Split data
                list<list<float>> X_train = map X[$1], fold.train_indices;
                list<float> y_train = map y[$1], fold.train_indices;
                list<list<float>> X_test = map X[$1], fold.test_indices;
                list<float> y_test = map y[$1], fold.test_indices;

                # Train and predict
                object model = model_factory(params, X_train, y_train);
                list<float> y_pred = predictor(model, X_test);

                # Score
                float score = scorer(y_test, y_pred);
                push fold_scores, score;
            }

            float mean_score = meanList(fold_scores);
            float std_score = stdList(fold_scores);

            push cv_results, {
                "params": params,
                "mean_score": mean_score,
                "std_score": std_score,
                "fold_scores": fold_scores,
            };

            if (!exists best_score || mean_score > best_score) {
                best_score = mean_score;
                best_params = params;
            }
        }

        return {
            "best_params": best_params,
            "best_score": best_score,
            "cv_results": cv_results,
        };
    }

    #! Generates the Cartesian product of parameter lists
    private static list<hash<auto>> cartesianProduct(hash<auto> grid) {
        list<string> param_names = grid.keys();
        if (!param_names.size()) {
            return ();
        }

        list<hash<auto>> result = (new hash<auto>(),);

        foreach string pname in (param_names) {
            list<auto> pvalues = grid{pname};
            list<hash<auto>> new_result();
            foreach hash<auto> combo in (result) {
                foreach auto val in (pvalues) {
                    hash<auto> new_combo = combo + {pname: val};
                    push new_result, new_combo;
                }
            }
            result = new_result;
        }

        return result;
    }

    #! Computes mean of a list of floats
    private static float meanList(list<float> values) {
        float sum = 0.0;
        foreach float v in (values) {
            sum += v;
        }
        return sum / values.size();
    }

    #! Computes standard deviation of a list of floats
    private static float stdList(list<float> values) {
        float m = GridSearch::meanList(values);
        float sq_sum = 0.0;
        foreach float v in (values) {
            sq_sum += (v - m) * (v - m);
        }
        return sqrt(sq_sum / values.size());
    }

    #! Creates stratified k-fold splits
    /** Groups indices by class label and optionally shuffles each group. Each group
        starts at fold zero and distributes its indices in round-robin order. A class
        with fewer samples than folds is absent from the last folds. If every class
        has fewer samples than folds, some test sets are empty.
    */
    static list<hash<auto>> stratifiedSplit(list<float> y, int n_folds, bool do_shuffle, int seed) {
        int n_samples = y.size();

        # Group indices by class label
        hash<string, list<int>> class_indices();
        for (int i = 0; i < n_samples; ++i) {
            string label = string(y[i]);
            if (!exists class_indices{label}) {
                class_indices{label} = ();
            }
            push class_indices{label}, i;
        }

        # Optionally shuffle within each class
        if (do_shuffle) {
            # a generator of its own, seeded for reproducibility
            MLRandom rng(seed);
            foreach string label in (class_indices.keys()) {
                list<int> indices = class_indices{label};
                # Fisher-Yates shuffle
                for (int i = indices.size() - 1; i > 0; --i) {
                    int j = rng.next(i + 1);
                    if (j != i) {
                        int tmp = indices[i];
                        indices[i] = indices[j];
                        indices[j] = tmp;
                    }
                }
                class_indices{label} = indices;
            }
        }

        # Assign each class's samples to folds round-robin
        list<list<int>> fold_test_indices();
        for (int f = 0; f < n_folds; ++f) {
            list<int> empty_fold();
            push fold_test_indices, empty_fold;
        }

        foreach string label in (class_indices.keys()) {
            list<int> indices = class_indices{label};
            for (int i = 0; i < indices.size(); ++i) {
                int fold_idx = i % n_folds;
                push fold_test_indices[fold_idx], indices[i];
            }
        }

        # Build fold structures matching CrossValidator output
        list<hash<auto>> folds();
        for (int f = 0; f < n_folds; ++f) {
            # Test indices for this fold
            list<int> test_idx = fold_test_indices[f];
            # Train indices = all indices NOT in test
            hash<string, bool> test_set();
            foreach int idx in (test_idx) {
                test_set{string(idx)} = True;
            }
            list<int> train_idx();
            for (int i = 0; i < n_samples; ++i) {
                if (!exists test_set{string(i)}) {
                    push train_idx, i;
                }
            }
            push folds, {
                "fold": f,
                "train_indices": train_idx,
                "test_indices": test_idx,
            };
        }

        return folds;
    }
}

} # namespace QoreMLUtils
