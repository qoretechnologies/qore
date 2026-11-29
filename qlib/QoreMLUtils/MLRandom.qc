# -*- mode: qore; indent-tabs-mode: nil -*-

/*  MLRandom.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace QoreMLUtils {
#! A seeded random number generator of its own for the randomized searches and shuffles of this module
/** The module never seeds the random number generator of the process with srand(): that generator is shared by
    every Program of the process (code that a restricting sandbox governs cannot seed it, see
    @ref sandbox_process_control), and another thread that calls rand() would make a seeded result irreproducible.
    The generator is the minimal standard generator of Park and Miller (multiplier 48271, modulus 2^31 - 1), whose
    products stay well within the range of an integer.
*/
class MLRandom {
    private {
        #! the modulus
        const M = 2147483647;
        #! the multiplier
        const A = 48271;

        #! the state, in 1 .. M - 1
        int state;
    }

    #! Creates the generator
    /** @param seed the seed; a value <= 0 seeds the generator from the current time
    */
    constructor(int seed) {
        if (seed <= 0) {
            seed = now_us().toInt();
        }
        # the state must not be 0, which the generator would keep
        state = seed % (M - 1) + 1;
        # the first value of small seeds is a multiple of the seed: it is discarded, so that the values of nearby seeds
        # are not related
        state = (state * A) % M;
    }

    #! Returns a random integer in 0 .. bound - 1
    /** @param bound the number of values, > 0
    */
    int next(int bound) {
        @assert(bound > 0);
        state = (state * A) % M;
        return state % bound;
    }
}
}
