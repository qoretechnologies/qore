# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! issue #7930: a foldl over an iterator whose expression raises releases its accumulator before its element
/** The AST interpreter's foldl releases its argument list (the accumulator, then the element) before its functional
    iterator when its expression raises an exception.  When no handler of the function enclosed a foldl over an
    iterator, the compiled modes released the iterator, which holds the element, at the function's exit before the
    accumulator.

    The frame's exit now releases a fold's accumulator and element before its iterator, and a call in the fold's
    expression that the element is given to (f($2)) leaves it in its slot, as the AST interpreter's argument list keeps
    it while the call runs (QoreIRIteratorCreateInstruction::exit_release_values).

    issue #7976: the temporaries of a fold's expression (the source of an inner fold, a temporary that a method is
    called on) are released before the fold's accumulator and element, as the AST interpreter releases them while the
    exception unwinds the expression (QoreIRIteratorCreateInstruction::exit_release_temps); the compiled modes released
    them after them, with the statement's temporaries.

    issue #7974: a fold over a fused pipeline (map and select stages over an iterator) released its accumulator and
    element in another order than the AST interpreter when its expression or a stage raised with no handler in the
    function, and its element, the value of the last stage, when the next value of the stage replaced it, after the
    next element, also on the normal path and with a handler; the input of a stage that raises (the element, or the
    value of the stage before it) is now released before the accumulator, the fold's values as for a fold over an
    iterator, and the element before the next element is taken.

    issue #8006: a map-select or a hash map-select whose predicate gave the element through a Phi
    (<tt>($2 ?? $1).n</tt>, a predicate that reads the implicit arguments) released the element after its partial
    result and its source when its expression raised: the Phi had the class of a member read's receiver, which the
    frame's exit releases after the other temporaries, and with a handler in the function the operator's exception
    cleanup left it to the handler.  The AST interpreter's operators hold no reference of their own to such a value: a
    Phi of elements and implicit arguments is now ordered as the element, and the exception cleanup releases the
    temporaries of the predicate before the element.  Native code also releases the iterators of every function last
    created first on the exits that release them all, not only in a function with a fold.  The sx_* cases run
    select, map-select and hash map-select over iterators and typed lists, nested, with and without a handler, with
    elements whose destructors print, and nested operators in functions without a fold that raise in a call, a
    constructor, a builtin operator and an iterator's next(); the sx_v_* cases chains of Phis, a ?: operator, a
    select and a map with a handler and a fold's expression.

    issue #8050: a fold whose expression gave its accumulator and its element through Phis
    (<tt>($3 ?? $1).n</tt>, <tt>($3 ?? $2).n</tt>) and raised released the accumulator after the element: the
    fold's exit lists and exception cleanup released the accumulator's and the element's slots, and the Phis, which
    the AST interpreter holds no reference of its own to, were released with the statement's temporaries after them;
    with a handler, the IR interpreter's implicit argument list of the fold, which can hold the only reference to the
    element, was released before the accumulator.  The Phis are now released with the accumulator and the element,
    and the fold's implicit-context cleanup releases the accumulator first.  The fx_* cases run such folds over
    iterators, lists, typed lists and a select, with and without a handler, nested, the first element as the
    accumulator, chains of Phis, Phis that can give either value, a raise in another call of the expression and a
    foldr with a handler.

    issue #8051: an AOT executable compiled with C++ unwinding (<tt>QORE_AOT_EH=1</tt>) left a function whose call
    raised an exception with no handler in the function through the function's shared landing pad, which released
    the statement's temporaries last registered first and left the implicit arguments, which hold an operator's
    element, to the caller: a select or a map-select released its element after its partial result, and a fold its
    element before its accumulator.  The landing pad of such a call now restores the implicit arguments and releases
    the statement's iterators and temporaries in the order of the exit of an exception check, and the AOT executable
    cases also run with C++ unwinding.

    issue #8076: a foldr with no handler in the function whose expression gave its accumulator and its element
    through Phis and raised released the list's elements before the accumulator in the compiled modes: its reverse
    iterator (IteratorCreateReverse) had no exit lists, so the Phis were released with the statement's temporaries,
    after the source list.  The reverse iterator is now an iterator-create instruction with the exit lists of a
    foldl, and the temporaries of the foldr's expression are released before them.  The rx_* cases run such foldrs
    over lists, typed lists and a select, the first element as the accumulator, chains of Phis, Phis that can give
    either value, temporaries of the expression and nested foldrs.

    issue #8075: on the normal path, a fold whose expression read the accumulator or the element through a Phi
    (<tt>($3 ?? $1).n</tt>) kept the Phi's reference in the IR interpreter (and so in the IR tier and in the calls
    that the jit and tiered modes run in it) until the next element replaced it, after the element: the AST
    interpreter releases its argument list, the accumulator and then the element, when the expression has given the
    next accumulator.  The Phis are now released then, in the order of the fold's exception paths.  The fn_* cases
    run such folds over iterators, lists, typed lists, a select and fused pipelines, nested, a foldr, with a handler,
    before a raise, chains of Phis, Phis that can give either value, a <tt>?*</tt> operator, Phis that are the
    next accumulator, and Phis that always give one value, which the optimizer replaces with it.

    issue #8089: native code (the JIT and AOT executables) released an element read through a Phi
    (<tt>($3 ?? $2).n</tt>) after the next element was taken, and the last element of a foldr after the source list:
    the Phi takes the element's slot over and kept it to its next value.  The release of the Phis before the next
    element now empties that slot in native code too.  The fn_foldr_* and fn_*_new cases run a foldr over a list and
    folds over an iterator that logs the creation of each element.
    issue #8095: a select, map-select or takewhile that is a stage of a fused pipeline (a map stage before it), whose
    predicate read the stage's input through a Phi (<tt>($2 ?? $1).n</tt>), released the input after the pipeline's
    iterator when its map expression or a later stage raised with a handler in the function: the pipeline's exception
    cleanup released no Phi, which kept its reference to the statement's temporaries.  The cleanup now releases the
    Phis of the stages' predicates that give their inputs first, as the cleanup of a map-select or a select over a
    list or an iterator does (qore#8006).  The fs_* cases run such stages after one and two map stages, over
    iterators and typed lists, with ??, ?:, ?* and chained Phis, predicates that are the Phi or give its object, a
    raise in the map expression, in the pipeline's map and in a later stage, a fold over such a pipeline, and foreach
    statements over such stages; fs_msel_phi, fs_msel_ternary, fs_sel_ternary, fs_sel_fold and the fs_foreach_*
    cases gave the order of the AST interpreter already and check that it stays so.

    issue #8096: in a foreach statement over a fused pipeline with a handler in the function, a stage that raised
    after a map stage released the map stage's value, its input, after the pipeline's iterator: the iteration's
    exception cleanup released the element but not the values of the map stages, which the statement's temporaries
    released after it, and the raise of a stage released the temporaries of the statement that it had then before the
    cleanup ran.  The cleanup now releases the values of the map stages after the element and before the iterator, as
    for a pipeline in an expression (qore#7974), and the code of the stages releases nothing on an exception before
    it.  The ff_* cases run such loops over two and three map stages, iterators and typed lists, a select and a
    map-select (its predicate and its map expression) after a map stage, a take, the Phis of a select, map-select or
    takewhile before a map stage (qore#8095), map stages whose value is a Phi, a stage that calls the raising function
    with its input, a raise in the loop's body, a handler-less fused foreach (ff_no_handler), a chained predicate Phi
    over a map stage with a normal iteration before the raise (ff_phi_sel_takeover), and an element-derived stage Phi
    read by a later select when next() raises (ff_stage_phi_sel_next); ff_direct and ff_body gave the order of the AST
    interpreter already.

    issue #8242: native code (the JIT and AOT executables) of a line of fixes of fused pipelines released the last
    element of a map-select over an iterator whose predicate was a Phi that can only give the element
    (<tt>($1.n == "x" ? $1 : $1)</tt>) after the iterator.  The tp_* cases run such a map-select, one with
    <tt>($1 ?? $1)</tt>, a select, a hash map-select and a map-select with a handler.

    fold-release-order.q runs folds, maps, selects, a hash map, a streaming operator and a foreach statement whose
    body raises, with and without a handler in the function, nested folds (three deep), folds in a loop, in a
    destructor, before a raise, in a foreach statement, in two and three operators (two and three maps with their
    sources), as a return value and a call's argument, over an iterator whose next() raises before or after the
    first element, over a weak reference and locals, with accumulators whose destructors raise, in functions whose
    only handlers are on_error and on_exit, folds whose expression has temporaries (inner sources, temporary
    receivers, call arguments, a map, the partial results of a map and a select that raise), and logs the release of
    every object. Its output with the AST interpreter is checked, and it must be the same in every other execution
    mode and on the IR tier, also with a debugger attached (which holds the frames' return values and dismisses the
    exception of one fold's statement), as AOT executables compiled with -O0 and -O3, and with a debugger attached
    to such an executable, whose functions then run their serialized debug IR.
*/
class FoldReleaseOrderTestBase inherits QUnit::Test {
    public {
        #! the output of the AST interpreter
        const AstLines = (
            "foldl_it: rel a1; rel a2; catch BODY",
            "foldl_it_ctx: rel b1; rel b2; catch BODY",
            "foldl_list: rel c1; rel c2; rel c3; catch BODY",
            "foldl_tlist: rel d1; rel d2; rel d3; catch BODY",
            "foldl_acc: rel e1; rel e2; rel e1+e2+e3; rel e1+e2; rel e3; catch BODY",
            "foldl_acc_list: rel x1+x2+x3; rel x1+x2; rel x1; rel x2; rel x3; catch BODY",
            "foldl_acc_tlist: rel y1+y2+y3; rel y1+y2; rel y1; rel y2; rel y3; catch BODY",
            "foldl_first: rel z1; rel z2; catch BODY",
            "foldr_list: rel g1; rel g2; rel g3; catch BODY",
            "foldr_acc: rel h3+h2+h1; rel h3+h2; rel h1; rel h2; rel h3; catch BODY",
            "map_it: rel i2; rel i1; catch BODY",
            "map_it_ctx: rel j2; rel j1; catch BODY",
            "map_list: rel k1; rel k2; rel k3; catch BODY",
            "map_new: rel l1; rel l2x; rel l2; rel l1x; catch BODY",
            "select_it: rel m2; rel m1; catch BODY",
            "map_select_it: rel n3; rel n1; rel n2; catch BODY",
            "hmap_it: rel o2; rel o1; catch BODY",
            "take_it: rel p2; rel p1; catch BODY",
            "foreach_it: rel q1; rel q2; catch BODY",
            "foldl_it_handler: rel r1; rel r2; inner catch",
            "foldl_acc_handler: rel s1; rel s2; rel s1+s2+s3; rel s1+s2; rel s3; inner catch",
            "foldl_it_normal: rel t1; rel t2; rel t1+t2; rel t3; result t1+t2+t3; rel t1+t2+t3",
            "foldl_args: rel u1; rel u2; rel u1+u2; rel u3; catch BODY",
            "foldl_nested: rel v1; rel v2; rel v1+v2; rel v3; rel w1; rel w2; catch BODY",
            "foldl_nested_outer: rel aa1; rel aa2; rel aa3; rel ab1; rel ab2; catch BODY",
            "foldl_loop: rel ac01; rel ac02; rel ac01+ac02; rel ac03; rel ac01+ac02+ac03; rel ac11; rel ac12;"
                " rel ac11+ac12; rel ac13; catch BODY",
            "foldl_break: rel ad1; rel ad2; rel ad1+ad2; rel ad3; rel ad1+ad2+ad3; catch AFTER",
            "foldl_after: rel ae1; rel ae2; rel ae1+ae2; rel ae3; rel ae1+ae2+ae3; catch AFTER",
            "foldl_rethrow: rel af1; rel af2; rel af1+af2; rel af3; inner catch; catch BODY",
            "foldl_handler_after: rel ag1; rel ag2; rel ag1+ag2; rel ag3; catch BODY",
            "foldl_dtor: rel ah1; rel ah2; rel ah1+ah2; rel ah3; catch BODY",
            "foldl_acc_ctx: rel ai1; rel ai2; rel ai1+ai2; rel ai3; catch BODY",
            "foldl_next: rel aj1; rel aj2; rel aj1+aj2; catch NEXT",
            "foldl_inner_src: rel fa1; rel fa2; rel iterator fa; rel fb1; rel fb2; rel iterator fb; catch BODY",
            "foldl_recv: rel ga1; rel ga2; rel iterator ga; rel ga1+ga2; rel gb1; rel gb2; rel iterator gb; catch BODY",
            "foldl_recv_method: rel tgc2; rel gc1; rel gc2; rel iterator gc; catch BODY",
            "foldl_recv_inner: rel bf1; rel bf2; rel iterator bf; rel bf1+bf2; rel bg1; rel bg2; rel iterator bg;"
                " catch BODY",
            "foldl_call_temps: rel bbh2; rel abh2; rel bh1; rel bh2; rel iterator bh; catch BODY",
            "foldl_nested3: rel bk1; rel bk2; rel iterator bk; rel bj1; rel bj2; rel iterator bj; rel bi1; rel bi2;"
                " rel iterator bi; catch BODY",
            "foldl_inner_loop: rel bl01; rel bl02; rel iterator bl0; rel bl01+bl02; rel bm01; rel bm02;"
                " rel iterator bm0; rel bm01+bl01+bl02; rel bl11; rel bl12; rel iterator bl1; rel bm11; rel bm12;"
                " rel iterator bm1; catch BODY",
            "foldl_inner_handler: rel bn1; rel bn2; rel iterator bn; rel bo1; rel bo2; rel iterator bo; inner catch",
            "foldl_recv_handler: rel tbp2; rel bp1; rel bp2; rel iterator bp; inner catch",
            "foldl_map_recv: rel tbq1; rel bq1; rel tbq2; rel bq2; rel iterator bq; rel br1; rel br2;"
                " rel iterator br; catch BODY",
            "foldl_inner_normal: rel bs1; rel bs2; rel iterator bs; rel bs1+bs2; rel bt1; rel bt2; rel iterator bt;"
                " result bt1+bs1+bs2; rel bt1+bs1+bs2",
            "foldl_map_part: rel cu2; rel cu1; rel iterator cu; rel cv1; rel cv2; rel iterator cv; catch BODY",
            "foldl_select_part: rel cw2; rel cw1; rel iterator cw; rel cx1; rel cx2; rel iterator cx; catch BODY",
            "foldl_map_part_nested: rel cy1; rel cy2; rel ecy2; rel ecy1; rel iterator cy; rel cz1; rel cz2;"
                " rel iterator cz; catch BODY",
            "foldl_map_list: rel da1; rel da2; rel da3; rel db1; rel db2; rel iterator db; catch BODY",
            "foldl_select_list: rel dc1; rel dc2; rel dc3; rel dd1; rel dd2; rel iterator dd; catch BODY",
            "foldl_map_new: rel n2; rel n1; rel de1; rel de2; rel iterator de; catch BODY",
            "foldl_dtor_raises: rel throw1; rel throw2; catch BODY, DTOR, DTOR",
            "foldl_acc_dtor_raises: rel ao2throw; rel ao1; rel ao2; catch BODY, DTOR",
            "foldl_in_foreach: rel aq1; rel aq2; rel aq1+aq2; rel aq3; rel aq1+aq2+aq3; rel ap1; rel aq1; rel aq2;"
                " rel ap2; catch BODY",
            "foldl_ret: rel ar1; rel ar2; catch BODY",
            "foldl_arg: rel as1; rel as2; catch BODY",
            "foldl_in_maps: rel au1; rel au2; rel au1+au2; rel au3; rel av1; rel aw1; catch BODY",
            "foldl_in_three: rel bc1; rel bc2; rel bc1+bc2; rel bc3; rel bd1; rel be1; catch BODY",
            "foldl_in_maps_iters: rel fc1; rel fc2; rel fc1+fc2; rel fc3; rel iterator fc; rel fd1; rel iterator fd;"
                " rel fe1; rel iterator fe; catch BODY",
            "foldl_in_maps_lists: rel fg1; rel fg2; rel fg1+fg2; rel fg3; rel iterator fg; rel fh1; rel fh2; rel fh3;"
                " rel fi1; rel fi2; rel fi3; catch BODY",
            "foldl_in_maps3: rel fj1; rel fj2; rel fj1+fj2; rel fj3; rel iterator fj; rel fk1; rel iterator fk;"
                " rel fl1; rel iterator fl; rel fm1; rel iterator fm; catch BODY",
            "foldl_in_maps_new: rel fn1; rel fn2; rel fn1+fn2; rel fn3; rel iterator fn; rel fofp11;"
                " rel iterator fofp1; rel fp1; rel iterator fp; catch BODY",
            "foldl_in_maps_handler: rel fq1; rel fq2; rel fq1+fq2; rel fq3; rel iterator fq; rel fr1; rel iterator fr;"
                " rel fs1; rel iterator fs; inner catch",
            "foldl_weak: rel ax2; rel ax1; catch BODY",
            "foldl_locals: rel ay2; rel ay1; catch BODY",
            "foldl_before_first: catch NEXT",
            "foldl_on_error: rel ba1; rel ba2; on_error; catch BODY",
            "foldl_on_exit: rel bb1; rel bb2; on_exit; catch BODY",
            "pf_map: rel pa1; rel pa2; rel pa1x; rel pa2x; catch BODY",
            "pf_map3: rel pb1; rel pb2; rel pb1x; rel pb2x; rel pb3; rel pb1x+pb2x; rel pb3x; catch BODY",
            "pf_stage: rel pc1; rel pc2; rel pc1x; rel pc2x; rel pc3; rel pc1x+pc2x; catch STAGE",
            "pf_stage2: rel pd1; rel pd2; rel pd1x; catch STAGE",
            "pf_sel: rel pe1; rel pe2; rel pe3; rel pe1+pe2; catch BODY",
            "pf_sel_fold: rel pf1; rel pf2; rel pf1+pf2; rel pf3; catch BODY",
            "pf_first: rel pg1; rel pg2; rel pg1x; rel pg2x; catch BODY",
            "pf_first3: rel ph1; rel ph2; rel ph1x; rel ph3; rel ph2x; rel ph3x; catch BODY",
            "pf_coalesce: rel pi1; rel pi2; rel pi1x; catch STAGE",
            "pf_args: rel pj1; rel pj2; rel pj1x; rel pj2x; rel pj3; rel pj1x+pj2x; rel pj3x; catch BODY",
            "pf_args_stage: rel pk1; rel pk2; rel pk1x; rel pk2x; rel pk3; rel pk1x+pk2x; catch STAGE",
            "pf_two_maps: rel pl1; rel pl1x; rel pl2; rel pl2x; rel pl1xx; rel pl2xx; catch BODY",
            "pf_two_maps_inner: rel pm1; rel pm1x; rel pm2; rel pm1xx; catch STAGE",
            "pf_two_maps_outer: rel pn1; rel pn1x; rel pn2; rel pn2x; rel pn1xx; rel pn2xx; rel pn3; rel pn3x;"
                " rel pn1xx+pn2xx; catch STAGE",
            "pf_three_maps: rel po1; rel po1x; rel po1xx; rel po2; rel po2x; rel po2xx; rel po1xxx; rel po2xxx;"
                " rel po3; rel po3x; rel po3xx; rel po1xxx+po2xxx; rel po3xxx; catch BODY",
            "pf_sel_map: rel pp1; rel pp2; rel pp1x; rel pp2x; rel pp3; rel pp1x+pp2x; rel pp3x; catch BODY",
            "pf_sel_map_stage: rel pq1; rel pq2; rel pq1x; rel pq2x; rel pq3; rel pq1x+pq2x; catch STAGE",
            "pf_map_sel: rel pr1; rel pr2; rel pr1x; rel pr2x; rel pr3; rel pr1x+pr2x; rel pr3x; catch BODY",
            "pf_map_sel_stage: rel ps1; rel ps2; rel ps1x; rel ps2x; rel ps3; rel ps3x; rel ps1x+ps2x; catch BODY",
            "pf_map_sel_map: rel pt1; rel pt1x; rel pt2; rel pt2x; rel pt1xx; rel pt2xx; rel pt3; rel pt3x;"
                " rel pt1xx+pt2xx; rel pt3xx; catch BODY",
            "pf_sel_skip: rel pu1; rel pu2; rel pu3; rel pu1x; rel pu3x; catch BODY",
            "pf_two_sels: rel py1; rel py2; rel py3; rel py1+py2; catch BODY",
            "pf_takewhile: rel pz1; rel pz2; rel pz3; rel pz1+pz2; catch BODY",
            "pf_takewhile_map: rel qg1; rel qg2; rel qg1x; rel qg2x; rel qg3; rel qg1x+qg2x; rel qg3x; catch BODY",
            "pf_map_select: rel qh1; rel qh2; rel qh1x; rel qh2x; rel qh3; rel qh1x+qh2x; catch BODY",
            "pf_map_select_fold: rel qi1; rel qi2; rel qi1x; rel qi2x; rel qi3; rel qi1x+qi2x; rel qi3x; catch BODY",
            "pf_take: rel qj1; rel qj2; rel qj1x; rel qj2x; catch BODY",
            "pf_sel_loop: rel qk01; rel qk02; rel qk01+qk02; rel qk03; rel qk01+qk02+qk03; rel qk12; rel qk11;"
                " catch BODY",
            "pf_sel_temp: rel tql1; rel tql2; rel ql1; rel ql2; rel tql3; rel ql3; rel ql1+ql2; catch BODY",
            "pf_sel_temp_handler: rel tqm1; rel tqm2; rel qm1; rel qm2; rel tqm3; rel qm3; rel qm1+qm2; inner catch",
            "pf_sel_nested: rel qr2; rel qr1; catch BODY",
            "pf_sel_dismiss: rel qn2; rel qn1; catch DIVISION-BY-ZERO",
            "pf_sel_map_dismiss: rel qo1; rel qo2; rel qo2x; rel qo1x; catch DIVISION-BY-ZERO",
            "pf_sel_fold_dismiss: rel qp1; rel qp2; catch DIVISION-BY-ZERO",
            "pf_map_fold_dismiss: rel qq1; rel qq2; rel qq1x; rel qq2x; catch DIVISION-BY-ZERO",
            "pf_local: rel pw1; rel pw2; rel pv; catch BODY",
            "pf_local_assigned: rel px1; rel px2; rel px1x; rel px2x; catch BODY",
            "pf_nested: rel qb1; rel qb2; rel qa1; rel qa2; rel qa1x; rel qa2x; rel iterator qa; rel qb1y; rel qb2y;"
                " rel iterator qb; catch BODY",
            "pf_nested_outer: rel qd1; rel qd2; rel qc1; rel qc2; rel qc1x; rel qc2x; rel iterator qc; rel qc1x+qc2x;"
                " rel qd1y; rel qd2y; rel iterator qd; catch BODY",
            "pf_in_map: rel qe1; rel qe2; rel qe1x; rel qe2x; rel qe3; rel qe1x+qe2x; rel qe3x; rel iterator qe;"
                " rel qf1; rel iterator qf; catch BODY",
            "pf_map_handler: rel ra1; rel ra2; rel ra1x; rel ra2x; inner catch",
            "pf_stage_handler: rel rb1; rel rb2; rel rb1x; rel rb2x; rel rb3; rel rb1x+rb2x; inner catch",
            "pf_sel_handler: rel rc1; rel rc2; rel rc3; rel rc1+rc2; inner catch",
            "pf_first_handler: rel rd1; rel rd2; rel rd1x; rel rd2x; inner catch",
            "pf_two_maps_handler: rel re1; rel re1x; rel re2; rel re2x; rel re1xx; rel re2xx; rel re3; rel re3x;"
                " rel re1xx+re2xx; inner catch",
            "pf_normal: rel sa1; rel sa2; rel sa1x; rel sa2x; rel sa3; rel sa1x+sa2x; rel sa3x;"
                " result sa1x+sa2x+sa3x; rel sa1x+sa2x+sa3x",
            "pf_normal_first: rel sb1; rel sb2; rel sb1x; rel sb3; rel sb2x; result sb3x; rel sb3x",
            "pf_normal_add: rel sc1; rel sc2; rel sc1x; rel sc2x; rel sc3; rel sc1x+sc2x; rel sc3x;"
                " result sc1x+sc2x+sc3x; rel sc1x+sc2x+sc3x",
            "pf_normal_two_maps: rel sd1; rel sd1x; rel sd2; rel sd2x; rel sd1xx; rel sd2xx; rel sd3; rel sd3x;"
                " rel sd1xx+sd2xx; rel sd3xx; result sd1xx+sd2xx+sd3xx; rel sd1xx+sd2xx+sd3xx",
            "pf_normal_sel_map: rel se1; rel se2; rel se3; rel se1x; rel se3x; result se1x+se3x; rel se1x+se3x",
            "pf_normal_local: rel sp01; rel sp02; rel sp03; rel so+so; result so+so+so; rel so+so+so; rel sp11;"
                " rel sp12; rel sp13; rel so+so; result so+so+so; rel so+so+so; rel so",
            "pf_normal_sel: rel sf1; rel sf2; rel sf1+sf2; rel sf3; result sf1+sf2+sf3; rel sf1+sf2+sf3",
            "foldl_dismiss: rel at1; rel at2; catch DIVISION-BY-ZERO",
            "sx_v_sel_h: rel va3; rel va1; rel va2; inner catch",
            "sx_v_sel_n_h: rel vb3; rel vb1; rel vb2; inner catch",
            "sx_v_map_h: rel vc1; rel vc2; rel vc3; inner catch",
            "sx_v_map_n_h: rel vd1; rel vd2; rel vd3; inner catch",
            "sx_v_fold: rel ve1; rel ve2; rel ve3; catch BODY",
            "sx_v_chain: rel vg3; rel vg1; rel vg2; catch BODY",
            "sx_v_ternary: rel vh3; rel vh1; rel vh2; catch BODY",
            "sx_v_ternary_h: rel vi3; rel vi1; rel vi2; inner catch",
            "sx_v_foreach: rel vj1; rel vj2; rel vj3; catch BODY",
            "fs_msel: rel fsa1; rel fsa2; rel fsa2x; rel fsa1x; rel iterator fsa; inner catch",
            "fs_msel_me: rel fsb1; rel fsb2; rel fsb2x; rel fsb1x; rel iterator fsb; inner catch",
            "fs_msel_phi: rel fsc1; rel fsc2; rel fsc2x; rel fsc1x; rel iterator fsc; inner catch",
            "fs_msel_ternary: rel fsd1; rel fsd2; rel fsd2x; rel fsd1x; rel iterator fsd; inner catch",
            "fs_msel_vcoalesce: rel fse1; rel fse2; rel fse2x; rel fse1x; rel iterator fse; inner catch",
            "fs_msel_chain: rel fsf1; rel fsf2; rel fsf2x; rel fsf1x; rel iterator fsf; inner catch",
            "fs_msel_two_maps: rel fsg1; rel fsg1x; rel fsg2; rel fsg2x; rel fsg2xx; rel fsg1xx; rel iterator fsg;"
                " inner catch",
            "fs_msel_list: rel fsh2x; rel fsh1x; rel fsh1; rel fsh2; rel fsh3; inner catch",
            "fs_msel_later: rel fsi1; rel fsi1x; rel fsi1xx; rel iterator fsi; inner catch",
            "fs_msel_later_stage: rel fsj1; rel fsj1x; rel fsj1xx; rel iterator fsj; inner catch",
            "fs_sel: rel fsk1; rel fsk2; rel fsk2x; rel fsk1x; rel iterator fsk; inner catch",
            "fs_sel_ternary: rel fsl1; rel fsl2; rel fsl2x; rel fsl1x; rel iterator fsl; inner catch",
            "fs_sel_stage: rel fsm1; rel fsm1x; rel iterator fsm; inner catch",
            "fs_sel_two_maps: rel fsn1; rel fsn1x; rel fsn2; rel fsn2x; rel fsn2xx; rel fsn1xx; rel iterator fsn;"
                " inner catch",
            "fs_sel_list: rel fso2x; rel fso1x; rel fso1; rel fso2; rel fso3; inner catch",
            "fs_sel_fold: rel fst1; rel fst2; rel fst1x; rel fst2x; rel iterator fst; inner catch",
            "fs_takewhile: rel fss1; rel fss2; rel fss2x; rel fss1x; rel iterator fss; inner catch",
            "fs_foreach_msel: body fsp1; rel fsp2; rel iterator fsp; rel fsp1; inner catch",
            "fs_foreach_sel: body fsq1; rel fsq2; rel iterator fsq; rel fsq1; inner catch",
            "fs_foreach_sel_body: body fsr1; rel fsr1; rel iterator fsr; rel fsr2; inner catch",
            "ff_two_maps: rel ffa1; rel ffa1x; body ffa1xy; rel ffa2; rel ffa2x; rel iterator ffa; rel ffa1xy;"
                " inner catch",
            "ff_new: rel ffb1; rel ffb1x; body 1; rel ffb2; rel ffb2x; rel iterator ffb; inner catch",
            "ff_three_maps: rel ffc1; rel ffc1x; rel ffc1xx; body ffc1xxy; rel ffc2; rel ffc2x; rel ffc2xx;"
                " rel iterator ffc; rel ffc1xxy; inner catch",
            "ff_three_maps_mid: rel ffd1; rel ffd1x; rel ffd1xy; body ffd1xyx; rel ffd2; rel ffd2x; rel iterator ffd;"
                " rel ffd1xyx; inner catch",
            "ff_list: rel ffe1x; body ffe1xy; rel ffe2x; rel ffe1; rel ffe2; rel ffe3; rel ffe1xy; inner catch",
            "ff_map_sel: rel fff1; body fff1x; rel fff2; rel fff2x; rel iterator fff; rel fff1x; inner catch",
            "ff_map_msel: rel ffg1; rel ffg1x; body ffg1xy; rel ffg2; rel ffg2x; rel iterator ffg; rel ffg1xy;"
                " inner catch",
            "ff_map_msel_pred: rel ffh1; rel ffh1x; body ffh1xx; rel ffh2; rel ffh2x; rel iterator ffh; rel ffh1xx;"
                " inner catch",
            "ff_map_msel_obj: rel ffi1; rel ffi1x; body ffi1xy; rel ffi2; rel ffi2x; rel iterator ffi; rel ffi1xy;"
                " inner catch",
            "ff_take: rel ffk1; rel ffk1x; body ffk1xy; rel ffk2; rel ffk2x; rel iterator ffk; rel ffk1xy; inner catch",
            "ff_stage_ternary: rel ffs1; rel ffs1x; body ffs1xy; rel ffs2; rel ffs2x; rel iterator ffs; rel ffs1xy;"
                " inner catch",
            "ff_stage_coalesce: rel fft1; rel fft1x; body fft1xy; rel fft2; rel fft2x; rel iterator fft; rel fft1xy;"
                " inner catch",
            "ff_stage_input: rel ffu1; rel iterator ffu; inner catch",
            "ff_direct: rel ffr1; rel ffr1x; body ffr1xx; rel ffr2; rel ffr2x; rel iterator ffr; rel ffr1xx;"
                " inner catch",
            "ff_body: rel ffj1; rel ffj1x; body ffj1xx; rel ffj2; rel ffj2x; rel ffj1xx; rel iterator ffj;"
                " rel ffj2xx; inner catch",
            "ff_phi_sel: rel ffl1; rel ffl1x; rel iterator ffl; inner catch",
            "ff_phi_msel: rel ffm1; rel ffm1x; rel ffm1xx; rel iterator ffm; inner catch",
            "ff_phi_takewhile: rel ffn1; rel ffn1x; rel iterator ffn; inner catch",
            "ff_phi_msel_map: rel ffo1; rel ffo1x; rel iterator ffo; inner catch",
            "ff_no_handler: rel ffp1; rel ffp1x; body ffp1xy; rel ffp2; rel ffp2x; rel iterator ffp; rel ffp1xy;"
                " catch BODY",
            "ff_phi_sel_takeover: rel ffq1; rel ffq1x; body ffq1xy; rel ffq2; rel ffq2x; rel iterator ffq;"
                " rel ffq1xy; inner catch",
            "ff_stage_phi_sel_next: body ffv1; rel iterator ffv; rel ffv1; inner catch",
            "sx_sel: rel sa3; rel sa1; rel sa2; catch BODY",
            "sx_sel_list: rel sb1; rel sb2; rel sb3; catch BODY",
            "sx_sel_lit: rel sq3; rel sq1; rel sq2; rel iterator sq; catch BODY",
            "sx_msel_body: rel sc3; rel sc1; rel sc2; catch BODY",
            "sx_msel_pred: rel sd3; rel sd1; rel sd2; catch BODY",
            "sx_msel_both: rel se3; rel se1; rel se2; catch BODY",
            "sx_msel_new: rel sf1; rel sf2x; rel sf2; rel sf1x; catch BODY",
            "sx_msel_list: rel sr1; rel sr2; rel sr3; catch BODY",
            "sx_sel_print: rel ta3; rel ta1; rel ta2; catch BODY",
            "sx_msel_print: rel tb3; rel tb1; rel tb2; catch BODY",
            "sx_sel_h: rel ua3; rel ua1; rel ua2; inner catch",
            "sx_msel_body_h: rel ub3; rel ub1; rel ub2; inner catch",
            "sx_msel_pred_h: rel uc3; rel uc1; rel uc2; inner catch",
            "sx_msel_print_h: rel ud3; rel ud1; rel ud2; inner catch",
            "sx_sel_nested: rel iterator shsg1; rel shsg11; rel shsg12; rel shsg13; rel shsg22; rel shsg21;"
                " rel iterator shsg2; rel sg2; rel sg1; rel iterator sg; catch BODY",
            "sx_msel_nested: rel iterator sjsi1; rel si1; rel sjsi22; rel sjsi21; rel iterator sjsi2; rel si2;"
                " rel sjsi11; rel sjsi12; rel sjsi13; rel iterator si; catch BODY",
            "sx_sel_in_map: rel iterator slsk1; rel sk1; rel slsk22; rel slsk21; rel iterator slsk2; rel sk2;"
                " rel slsk11; rel slsk12; rel slsk13; rel iterator sk; catch BODY",
            "sx_msel_in_sel: rel iterator vfve1; rel vfve11; rel vfve12; rel vfve13; rel vfve22; rel vfve21;"
                " rel iterator vfve2; rel ve2; rel ve1; rel iterator ve; catch BODY",
            "sx_nested_h: rel iterator vhvg1; rel vg1; rel vhvg22; rel vhvg21; rel iterator vhvg2; rel vg2; rel vhvg11;"
                " rel vhvg12; rel vhvg13; rel iterator vg; inner catch",
            "sx_two_maps: rel iterator snsm1; rel sm1; rel snsm22; rel snsm21; rel iterator snsm2; rel sm2; rel snsm11;"
                " rel snsm12; rel iterator sm; catch BODY",
            "sx_map_sel: rel iterator spso1; rel so1; rel spso22; rel spso21; rel iterator spso2; rel so2; rel spso11;"
                " rel spso12; rel iterator so; catch BODY",
            "sx_three: rel iterator wcwbwa11; rel wbwa11; rel wcwbwa121; rel iterator wcwbwa12; rel wbwa12;"
                " rel wcwbwa111; rel wcwbwa112; rel iterator wbwa1; rel wa1; rel iterator wa; catch BODY",
            "sx_two_maps_list: rel wd2; rel wd1; rel iterator wd; rel we1; rel we2; rel we3; catch BODY",
            "sx_two_maps_bi: rel wgwf11; rel wgwf12; rel iterator wgwf1; rel wf1; rel wgwf21; rel wgwf22;"
                " rel iterator wgwf2; rel wf2; rel iterator wf; catch DIVISION-BY-ZERO",
            "sx_next3: rel xaxbxc111; rel xaxbxc112; rel iterator xaxbxc11; rel xbxc11; rel xaxbxc121;"
                " rel iterator xaxbxc12; rel xbxc12; rel iterator xbxc1; rel xc1; rel iterator xc; catch NEXT",
            "sx_next_sel: rel iterator xdxexf11; rel xexf11; rel iterator xdxexf12; rel xdxexf121; rel xexf12;"
                " rel xdxexf111; rel xdxexf112; rel iterator xexf1; rel xf1; rel iterator xf; catch NEXT",
            "sx_msel_pred_only: rel ya3; rel ya1; rel ya2; catch BODY",
            "sx_msel_tlist_h: rel yb1; rel yb2; rel yb3; inner catch",
            "sx_hmsel: rel yc3; rel yc1; rel yc2; catch BODY",
            "sx_hmsel2: rel yd3; rel yd1; rel yd2; catch BODY",
            "sx_hmsel_h: rel ye3; rel ye1; rel ye2; inner catch",
            "sx_hmsel_tlist: rel yf1; rel yf2; rel yf3; catch BODY",
            "sx_hmsel_tlist_h: rel yg1; rel yg2; rel yg3; inner catch",
            "sx_msel_recv: rel yh1; rel yh2; rel yh3; catch BODY",
            "sx_msel_pred_raise: rel yi3; rel yi1; rel yi2; catch BODY",
            "sx_msel_lit: rel yj3; rel yj1; rel yj2; rel iterator yj; catch BODY",
            "sx_ctor: rel zbza11; rel zbza12; rel iterator zbza1; rel za1; rel iterator za; catch CTOR",
            "sx_ctor3: rel zezdzc111; rel zezdzc112; rel iterator zezdzc11; rel zdzc11; rel zezdzc121;"
                " rel iterator zezdzc12; rel zdzc12; rel iterator zdzc1; rel zc1; rel iterator zc; catch CTOR",
            "sx_ctor_sel: rel zgzf12; rel zgzf11; rel iterator zgzf1; rel zf1; rel iterator zf; catch CTOR",
            "sx_bi: rel zizh11; rel zizh12; rel iterator zizh1; rel zh1; rel iterator zh; catch DIVISION-BY-ZERO",
            "sx_iters: rel ua112; rel ua111; rel iterator ua11; rel iterator ua1; rel iterator ua; catch BODY",
            "sx_iters_bi: rel ub111; rel ub112; rel iterator ub11; rel iterator ub1; rel iterator ub;"
                " catch DIVISION-BY-ZERO",
            "sx_iters_sel: rel iterator uc11; rel iterator uc1; rel iterator uc; catch RUNTIME-OVERLOAD-ERROR",
            "fx_it: rel ka1; rel ka2; rel ka1+ka2; rel ka3; catch BODY",
            "fx_elem: rel kb1; rel kb2; rel kb1+kb2; rel kb3; catch BODY",
            "fx_first: rel kc1; rel kc2; catch BODY",
            "fx_chain: rel kd1; rel kd2; rel kd1+kd2; rel kd3; catch BODY",
            "fx_list: rel ke1+ke2; rel ke1; rel ke2; rel ke3; catch BODY",
            "fx_tlist: rel kf1+kf2; rel kf1; rel kf2; rel kf3; catch BODY",
            "fx_lit: rel kg1; rel kg2; rel kg1+kg2; rel kg3; rel iterator kg; catch BODY",
            "fx_nested: rel kh1; rel kh2; rel kh1+kh2; rel kh3; rel iterator kh; rel ki1; rel ki2; rel iterator ki;"
                " catch BODY",
            "fx_inner_call: rel kj1; rel kj2; rel iterator kj; catch BODY",
            "fx_ctx: rel kk1; rel kk2; rel iterator kk; catch BODY",
            "fx_sel: rel kl1; rel kl2; rel kl1+kl2; rel kl3; catch BODY",
            "fx_h: rel la1; rel la2; rel la1+la2; rel la3; inner catch",
            "fx_first_h: rel lb1; rel lb2; inner catch",
            "fx_list_h: rel lc1+lc2; rel lc1; rel lc2; rel lc3; inner catch",
            "fx_chain_h: rel ld1; rel ld2; rel ld1+ld2; rel ld3; inner catch",
            "fx_nested_h: rel le1; rel le2; rel le1+le2; rel le3; rel iterator le; rel lf1; rel lf2;"
                " rel iterator lf; inner catch",
            "fx_inner_call_h: rel lg1; rel lg2; rel iterator lg; inner catch",
            "fx_ctx_h: rel lh1; rel lh2; rel iterator lh; inner catch",
            "fx_foldr_h: rel li3+li2; rel li1; rel li2; rel li3; inner catch",
            "fx_sel_h: rel lj1; rel lj2; rel lj1+lj2; rel lj3; inner catch",
            "fx_either: rel lk1; rel lk2; catch BODY",
            "fx_either_h: rel ll1; rel ll2; inner catch",
            "rx_list: rel ja3+ja2; rel ja1; rel ja2; rel ja3; catch BODY",
            "rx_tlist: rel jb3+jb2; rel jb1; rel jb2; rel jb3; catch BODY",
            "rx_elem: rel jc3+jc2; rel jc1; rel jc2; rel jc3; catch BODY",
            "rx_acc: rel jd3+jd2; rel jd1; rel jd2; rel jd3; catch BODY",
            "rx_first: rel je1; rel je2; rel je3; catch BODY",
            "rx_chain: rel jf3+jf2; rel jf1; rel jf2; rel jf3; catch BODY",
            "rx_either: rel jg1; rel jg2; rel jg3; catch BODY",
            "rx_sel: rel jh3+jh2; rel jh1; rel jh2; rel jh3; catch BODY",
            "rx_call_temps: rel bji2; rel aji2; rel ji1; rel ji2; rel ji3; catch BODY",
            "rx_inner_src: rel jj1; rel jj2; rel iterator jj; rel jk1; rel jk2; rel jk3; catch BODY",
            "rx_nested: rel jl3+jl2; rel jl1; rel jl2; rel jl3; rel jm1; rel jm2; rel jm3; catch BODY",
            "fn_it: rel ma1; rel ma2; rel ma1+ma2; rel ma3; result ma1+ma2+ma3; rel ma1+ma2+ma3",
            "fn_both: rel mb1; rel mb2; rel mb1+mb2; rel mb3; result mb1+mb2+mb3; rel mb1+mb2+mb3",
            "fn_chain: rel mc1; rel mc2; rel mc1+mc2; rel mc3; result mc1+mc2+mc3; rel mc1+mc2+mc3",
            "fn_either: rel md1; rel md2; rel md1+md2; rel md3; result md1+md2+md3; rel md1+md2+md3",
            "fn_first: rel me1; rel me2; result me1+me2; rel me1+me2",
            "fn_list: rel mf1+mf2; rel mf1; rel mf2; rel mf3; result mf1+mf2+mf3; rel mf1+mf2+mf3",
            "fn_list_both: rel mx1+mx2; rel mx1; rel mx2; rel mx3; result mx1+mx2+mx3; rel mx1+mx2+mx3",
            "fn_tlist: rel mg1+mg2; rel mg1; rel mg2; rel mg3; result mg1+mg2+mg3; rel mg1+mg2+mg3",
            "fn_lit: rel mh1; rel mh2; rel mh1+mh2; rel mh3; rel iterator mh; result mh1+mh2+mh3; rel mh1+mh2+mh3",
            "fn_inner: rel mi1; rel mi2; rel iterator mi; rel mi1+mi2; rel mj1; rel mj2; rel iterator mj;"
                " result mj1+mi1+mi2; rel mj1+mi1+mi2",
            "fn_sel: rel mk1; rel mk2; rel mk1+mk2; rel mk3; result mk1+mk2+mk3; rel mk1+mk2+mk3",
            "fn_pf: rel ml1; rel ml2; rel ml1x; rel ml2x; rel ml3; rel ml1x+ml2x; rel ml3x; result ml1x+ml2x+ml3x;"
                " rel ml1x+ml2x+ml3x",
            "fn_pf_elem: rel mm1; rel mm2; rel mm1x; rel mm2x; rel mm3; rel mm1x+mm2x; rel mm3x;"
                " result mm1x+mm2x+mm3x; rel mm1x+mm2x+mm3x",
            "fn_pf_sel: rel mn1; rel mn2; rel mn1x; rel mn2x; rel mn3; rel mn1x+mn2x; rel mn3x; result mn1x+mn2x+mn3x;"
                " rel mn1x+mn2x+mn3x",
            "fn_foldr: rel mo3+mo2; rel mo1; rel mo2; rel mo3; result mo3+mo2+mo1; rel mo3+mo2+mo1",
            "fn_h: rel mp1; rel mp2; rel mp1+mp2; rel mp3; result mp1+mp2+mp3; rel mp1+mp2+mp3",
            "fn_raise: rel mq1; rel mq2; rel mq1+mq2; rel mq3; catch BODY",
            "fn_raise_h: rel mr1; rel mr2; rel mr1+mr2; rel mr3; inner catch",
            "fn_empty: rel ms1; rel ms2; rel ms1+ms2; rel ms3; result ms1+ms2+ms3; rel ms1+ms2+ms3",
            "fn_ternary: rel mt1; rel mt2; rel mt1+mt2; rel mt3; result mt1+mt2+mt3; rel mt1+mt2+mt3",
            "fn_result: rel mu2; rel mu3; result mu1; rel mu1",
            "fn_result_elem: rel mv1; rel mv2; result mv3; rel mv3",
            "fn_result_chain: rel mw1; rel mw2; result mw3; rel mw3",
            "fn_foldr_both: rel my3+my2; rel my1; rel my2; rel my3; result my3+my2+my1; rel my3+my2+my1",
            "fn_foldr_elem: rel mz3+mz2; rel mz1; rel mz2; rel mz3; result mz3+mz2+mz1; rel mz3+mz2+mz1",
            "fn_elem_new: new na1; new na2; rel na1; rel na2; new na3; rel na1+na2; rel na3; result na1+na2+na3;"
                " rel na1+na2+na3",
            "fn_both_new: new nb1; new nb2; rel nb1; rel nb2; new nb3; rel nb1+nb2; rel nb3; result nb1+nb2+nb3;"
                " rel nb1+nb2+nb3",
            "fn_same: rel oa1; rel oa2; rel oa1+oa2; rel oa3; result oa1+oa2+oa3; rel oa1+oa2+oa3",
            "fn_same_cond: rel ob1; rel ob2; rel ob1+ob2; rel ob3; result ob1+ob2+ob3; rel ob1+ob2+ob3",
            "fn_same_elem: rel oc1; rel oc2; rel oc2+oc1; rel oc3; result oc3+oc2+oc1; rel oc3+oc2+oc1",
            "fn_same_foldr: rel od3+od2; rel od1; rel od2; rel od3; result od3+od2+od1; rel od3+od2+od1",
            "fn_same_pf: rel oe1; rel oe2; rel oe1x; rel oe2x; rel oe3; rel oe1x+oe2x; rel oe3x; result oe1x+oe2x+oe3x;"
                " rel oe1x+oe2x+oe3x",
            "fn_foldr_h: rel of3+of2; rel of1; rel of2; rel of3; result of3+of2+of1; rel of3+of2+of1",
            "fn_foldr_both_h: rel og3+og2; rel og1; rel og2; rel og3; result og3+og2+og1; rel og3+og2+og1",
            "tp_msel: rel ta1; rel ta2; rel ta3; rel iterator ta; result ta1,ta2,ta3",
            "tp_msel_coal: rel tc1; rel tc2; rel tc3; rel iterator tc; result tc1,tc2,tc3",
            "tp_sel: rel iterator te; result te1,te2,te3; rel te1; rel te2; rel te3",
            "tp_hmsel: rel tf1; rel tf2; rel tf3; rel iterator tf; result tf1,tf2,tf3",
            "tp_msel_h: rel tg1; rel tg2; rel tg3; rel iterator tg; result tg1,tg2,tg3",
        );

        #! the line of the case that the debugger dismisses with a debugger attached (the "debug" argument)
        const DismissedLine = "foldl_dismiss: rel at1; rel at2; after";

        #! the start of the lines that the destructor of an element of the sx_*_print cases prints
        const PrintPrefix = "  dtor ";

        #! the lines that the destructors print, in the order of the releases, before the line of their case
        const PrintedLines = (
            "  dtor ta3\n  dtor ta1\n  dtor ta2\nsx_sel_print: ",
            "  dtor tb3\n  dtor tb1\n  dtor tb2\nsx_msel_print: ",
            "  dtor ud3\n  dtor ud1\n  dtor ud2\nsx_msel_print_h: ",
        );
    }

    private {
        string qore_bin;
        string env;
        string script;
    }

    constructor(int part) : QUnit::Test("fold release order", "1.0", \ARGV) {
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);
        script = get_script_dir() + "/fold-release-order.q";

        if (part == 1) {
            addTestCase("AST interpreter", \astTest());
            addTestCase("execution modes", \modesTest());
            addTestCase("execution modes with a debugger", \modesTest(), "debug");
        }
        if (part == 2) {
            addTestCase("AOT executable -O0", \aotTest(), "-O0");
            addTestCase("AOT debug IR", \aotTest(), ("-g -O0", True));
            addTestCase("AOT executable -O0 with C++ unwinding", \aotTest(), ("-O0", False, True));
        }
        if (part == 3) {
            addTestCase("AOT executable -O3", \aotTest(), "-O3");
            addTestCase("AOT -O3 debug IR", \aotTest(), ("-g -O3", True));
            addTestCase("AOT executable -O3 with C++ unwinding", \aotTest(), ("-O3", False, True));
        }
        set_return_value(main());
    }

    #! checks the output of the AST interpreter, which the other modes must give
    private astTest() {
        string out = ast();
        # the lines that the destructors of PH print are checked in their places
        list<string> lines = select out.split("\n"), $1 && !$1.equalPartial(PrintPrefix);
        foreach string line in (AstLines) {
            assertTrue(inlist(line, lines), line);
        }
        foreach string printed in (PrintedLines) {
            assertTrue(out.find(printed) != -1, printed);
        }
        # every case runs three times
        assertEq(3 * AstLines.size(), lines.size());
    }

    #! runs the script in every execution mode and on the IR tier
    /** @param arg "debug" to run the cases with a debugger attached, which dismisses the exception of foldl_dismiss;
        code that starts while a debugger is attached runs on the AST interpreter in every mode, so the IR
        interpreter's run with a debugger (the frames' held returns and the dismissal's release of a fold's iterator
        and values) is that of the AOT executable's debug IR (see aotTest())
    */
    private modesTest(string arg = "") {
        string exp = ast(arg);
        if (arg == "debug") {
            assertTrue(inlist(DismissedLine, exp.split("\n")), "the debugger dismisses the exception");
        }
        foreach string mode in (ExecModeHarness::ExecModes) {
            if (mode == "ast") {
                continue;
            }
            assertEq(exp, ExecModeHarness::run(sprintf("%s %s --exec-mode=%s %s %s", env, qore_bin, mode, script,
                arg)), mode + " " + arg);
        }
        # with a debugger attached, tiered execution runs the code on the AST tier, so the IR tier is checked without
        # one only
        if (arg != "debug") {
            assertEq(exp, ExecModeHarness::run_ir_tier(sprintf("%s %s --exec-mode=tiered %s %s", env, qore_bin,
                script, arg)), ExecModeHarness::IRTierName + " " + arg);
        }
    }

    #! compiles the script with qcc and checks that the executable gives the output of the AST interpreter
    /** @param debug runs the executable with a debugger attached, so that its functions run their debug IR in the IR
        interpreter (the exit releases of the fold iterators and the exception cleanup releases of the folds are
        serialized with it)
        @param eh compiles the executable with C++ unwinding (QORE_AOT_EH=1), whose calls leave a function through
        landing pads (qore#8051)
    */
    private aotTest(string opt, bool debug = False, bool eh = False) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        TmpDir dir("fold-release-order-aot-");
        string exe = dir.path + "/fold-release-order";
        string out = ExecModeHarness::run_any(sprintf("%s%s %s %s -o %s %s", env, eh ? " QORE_AOT_EH=1" : "",
            qcc_bin, opt, exe, script));
        assertTrue(is_file(exe), "qcc " + opt + " compiles the script: " + out);
        string name = "AOT " + opt + (debug ? " debug IR" : "") + (eh ? " C++ unwinding" : "");
        # the debug IR releases the first element of a fold, its first accumulator, when the next one replaces it, as
        # the IR that it was made from does, also on the normal path (qore#7975): the whole output is that of the AST
        # interpreter with a debugger attached
        assertEq(ast(debug ? "debug" : ""), ExecModeHarness::run_any(sprintf("%s %s%s", env, exe,
            debug ? " debug" : "")), name);
    }

    #! returns the output of the script with the AST interpreter
    private string ast(string arg = "") {
        return ExecModeHarness::run(sprintf("%s %s --exec-mode=ast %s %s", env, qore_bin, script, arg));
    }
}
