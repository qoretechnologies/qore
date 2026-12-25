#!/usr/bin/env python3
"""Check that the child programs of tests run their @assert statements (qore#10087).

Inspect each command separately. The test tree uses literal paths, an assignment
to a worker variable, or a programTest case whose first argument is script.
Require a recognizable launch for each reference so a new idiom needs a check.
"""
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
COMMENTS = re.compile(r'/\*.*?\*/|#[^\n]*', re.S)
INTERPRETER = re.compile(r'--enable-debug\b|TestInterpreter::quoted_child_interpreter_options\(')
COMPILER = re.compile(r'--parse-option=(?:enable-debug|PO_ENABLE_DEBUG)\b')


def script_literal(name):
    return re.compile(r'''(?:["'/ ])''' + re.escape(name) + r'''(?=["' ])''')


def unchecked(source, name):
    """Return the line numbers of unchecked commands or unresolved script references."""
    source = COMMENTS.sub(lambda m: '\n' * m.group().count('\n'), source)
    literal = script_literal(name)
    statements = list(re.finditer(r'[^;]+;', source))
    for ref in statements:
        text = ref.group()
        path = literal.search(text)
        if not path:
            continue
        variable = None
        if r'\programTest()' in text:
            variable = 'script'
        elif 'sprintf(' not in text and 'backquote(' not in text:
            assignment = re.search(r'(\w+)\s*=\s*[^;]*$', text[:path.start()])
            if assignment:
                variable = assignment[1]

        if variable:
            argument = re.compile(r'[, (]\s*' + variable + r'\s*[,)]')
            commands = [s for s in statements if argument.search(s.group())
                        and re.search(r'\b(?:sprintf|backquote)\(', s.group())]
        else:
            commands = [ref]
        for command in commands or [ref]:
            code = command.group()
            option = COMPILER if re.search(r'\bqcc(?:_bin)?\b', code) else INTERPRETER
            prefix = code[:path.start()] if command is ref else code
            # Do not count an option passed as just one branch of a ternary.
            flag = option.search(prefix)
            if not flag or re.search(r"""[?:]\s*["']?\s*$""", prefix[:flag.start()]):
                start = command.start() + len(code) - len(code.lstrip())
                yield source.count('\n', 0, start) + 1


class AssertProgramsTest(unittest.TestCase):
    def test_commands(self):
        for binary, flag in [('qore', '--enable-debug'), ('qcc', '--parse-option=enable-debug')]:
            with self.subTest(binary=binary):
                good = f'backquote("{binary} {flag} worker.q");'
                bad = f'backquote("{binary} worker.q");'
                self.assertEqual(list(unchecked(good, 'worker.q')), [])
                self.assertEqual(list(unchecked(good + '\n' + bad, 'worker.q')), [2])
                late = f'backquote("{binary} worker.q {flag}");'
                self.assertEqual(list(unchecked(late, 'worker.q')), [1])

    def test_worker_variable(self):
        source = ('string worker = get_script_dir() + "/worker.q";\n'
                  'backquote(sprintf("%s --enable-debug %s", qore_bin, worker));\n'
                  'backquote(sprintf("%s -o out %s", qcc_bin, worker));')
        self.assertEqual(list(unchecked(source, 'worker.q')), [3])
        conditional = source.replace('qcc_bin, worker', 'qcc_bin, debug ? "--parse-option=enable-debug" : "", worker')
        self.assertEqual(list(unchecked(conditional, 'worker.q')), [3])

    def test_tree(self):
        programs = set()
        for program in ROOT.rglob('*.q'):
            code = COMMENTS.sub('', program.read_text(errors='replace'))
            if re.search(r'@assert\s*\(', code) and not re.search(r'(?m)^\s*%enable-debug\b', code):
                programs.add(program)
        self.assertTrue(programs)

        # Resolve bare names beside the caller and qualified paths from other directories.
        failures = []
        found = set()
        for caller in ROOT.rglob('*'):
            if caller.suffix not in ('.qtest', '.qc', '.qm', '.q') or not caller.is_file():
                continue
            source = caller.read_text(errors='replace')
            for program in programs:
                if program.name not in source:
                    continue
                name = program.name if caller.parent == program.parent else program.parent.name + '/' + program.name
                if not script_literal(name).search(COMMENTS.sub('', source)):
                    continue
                found.add(program)
                for line in unchecked(source, name):
                    failures.append(f'{caller.relative_to(ROOT)}:{line}: enable debugging for {program.name}')
        for program in programs - found:
            failures.append(f'{program.relative_to(ROOT)}: no caller found')
        self.assertEqual(failures, [])


if __name__ == '__main__':
    unittest.main()
