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
INTERPRETER = re.compile(r'(?<!\S)(?:--enable-debug|-G|(?:-p(?:=|\s+)?|--set-parse-option(?:=|\s+))enable-debug)(?!\S)')
COMPILER = re.compile(r'(?<!\S)--parse-option(?:=|\s+)(?:enable-debug|PO_ENABLE_DEBUG)(?!\S)')


def command_prefix(code, script):
    """Stop at the script, including when it occupies a %s in a command format.

    The test launchers use %s and %d with comma-separated arguments. Keep
    unknown substitutions as placeholders so they cannot supply a flag.
    """
    code = re.sub(r'"\s+"', '', code)
    fmt = re.search(r'\bsprintf\(\s*"([^"]*)"\s*,', code)
    if not fmt:
        path = script.search(code)
        return code[:path.start()].split('"')[-1] if path else ''
    command = fmt[1]
    path = script.search(command)
    if path:
        return command[:path.start()]
    args = code[fmt.end():].split(',')
    prefix = ''
    end = 0
    for slot, arg in zip(re.finditer(r'%[sd]', command), args):
        prefix += command[end:slot.start()]
        if script.search(arg):
            return prefix
        if 'TestInterpreter::quoted_child_interpreter_options(' in arg:
            prefix += '--enable-debug'
        else:
            prefix += slot.group()
        end = slot.end()
    return ''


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
            script = re.compile(r'\b' + variable + r'\b') if variable else literal
            if not option.search(command_prefix(code, script)):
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

    def test_loop_commands(self):
        case = r'addTestCase("rows", \programTest(), (get_script_dir() + "/rows.q", Expected));' + '\n'
        for tool, flags, fmt, args in (
            ('qore', ('--enable-debug', '-G', '-penable-debug', '-p enable-debug', '-p=enable-debug',
                      '--set-parse-option=enable-debug', '--set-parse-option enable-debug'),
             '%s %s {} --exec-mode=%s %s {} %d', 'env, qore_bin, mode, script, Rounds'),
            ('qcc', ('--parse-option=enable-debug', '--parse-option=PO_ENABLE_DEBUG', '--parse-option enable-debug'),
             '%s %s {} -O%d -o %s %s {}', 'env, qcc_bin, opt, exe, script'),
        ):
            for flag in flags:
                for before, after in ((flag, ''), ('', flag), (flag + '-off', ''), ('', '')):
                    with self.subTest(tool=tool, before=before, after=after):
                        command = f'sprintf("{fmt.format(before, after)}", {args});'
                        self.assertEqual(list(unchecked(case + command, 'rows.q')), [] if before == flag else [2])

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
