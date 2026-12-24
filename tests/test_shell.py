"""Регрессионные тесты для учебного командного интерпретатора."""

import os
import pathlib
import resource
import re
import signal
import subprocess
import tempfile
import unittest


PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[1]


class ShellTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build_dir = tempfile.TemporaryDirectory(prefix="myshell-tests-build-")
        cls.shell = pathlib.Path(cls.build_dir.name) / "mysh"
        sources = sorted((PROJECT_ROOT / "src").rglob("*.c"))
        command = [
            os.environ.get("CC", "cc"),
            "-std=c23",
            "-Wall",
            "-Wextra",
            "-D_POSIX_C_SOURCE=200809L",
            f"-I{PROJECT_ROOT / 'inc'}",
            "-o",
            str(cls.shell),
            *(str(source) for source in sources),
        ]
        subprocess.run(command, cwd=PROJECT_ROOT, check=True, capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls):
        cls.build_dir.cleanup()

    def setUp(self):
        self.work_dir = tempfile.TemporaryDirectory(prefix="myshell-test-case-")
        self.cwd = pathlib.Path(self.work_dir.name)

    def tearDown(self):
        self.work_dir.cleanup()

    def run_shell(self, command=None, stdin=None):
        args = [str(self.shell)]
        if command is not None:
            args.extend(["-c", command])
        return subprocess.run(
            args,
            input=stdin,
            stdin=subprocess.DEVNULL if stdin is None else None,
            cwd=self.cwd,
            capture_output=True,
            text=True,
            timeout=10,
        )

    def test_dump_tokens_prints_tokens_without_running_command(self):
        """Проверяет лексемы в --dump-tokens и отсутствие выполнения команды."""
        result = subprocess.run(
            [
                str(self.shell),
                "--dump-tokens",
                "-c",
                "echo 'token text' |& cat > tokens-side-effect.txt",
            ],
            cwd=self.cwd,
            capture_output=True,
            text=True,
            timeout=10,
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("value='token text' length=10", result.stdout)
        self.assertIn("|& - token pipe with stderr", result.stdout)
        self.assertIn("> - token greater", result.stdout)
        self.assertIn("eof token", result.stdout)
        self.assertFalse((self.cwd / "tokens-side-effect.txt").exists())

    def test_dump_ast_prints_tree_without_running_command(self):
        """Проверяет структуру AST в --dump-ast и отсутствие выполнения команд."""
        result = subprocess.run(
            [
                str(self.shell),
                "--dump-ast",
                "-c",
                "echo ast-only | cat > ast-side-effect.txt",
            ],
            cwd=self.cwd,
            capture_output=True,
            text=True,
            timeout=10,
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("NODE_PIPELINE (op: |)", result.stdout)
        self.assertIn('arg[0]: "echo"', result.stdout)
        self.assertIn('arg[1]: "ast-only"', result.stdout)
        self.assertIn('NODE_REDIR (op: >, file: "ast-side-effect.txt")', result.stdout)
        self.assertFalse((self.cwd / "ast-side-effect.txt").exists())

    def test_dump_tokens_reads_command_from_stdin(self):
        """Проверяет --dump-tokens, когда входная команда читается из stdin."""
        input_text = (PROJECT_ROOT / "tests" / "dump_input.txt").read_text()
        result = subprocess.run(
            [str(self.shell), "--dump-tokens"],
            input=input_text,
            cwd=self.cwd,
            capture_output=True,
            text=True,
            timeout=10,
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("value='stdin-dump' length=10", result.stdout)
        self.assertIn("| - token pipe", result.stdout)
        self.assertIn("eof token", result.stdout)
        self.assertFalse((self.cwd / "dump-stdin-side-effect.txt").exists())

    def test_dump_ast_reads_command_from_stdin(self):
        """Проверяет --dump-ast для команды, поданной через stdin."""
        input_text = (PROJECT_ROOT / "tests" / "dump_input.txt").read_text()
        result = subprocess.run(
            [str(self.shell), "--dump-ast"],
            input=input_text,
            cwd=self.cwd,
            capture_output=True,
            text=True,
            timeout=10,
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("NODE_PIPELINE (op: |)", result.stdout)
        self.assertIn('arg[1]: "stdin-dump"', result.stdout)
        self.assertFalse((self.cwd / "dump-stdin-side-effect.txt").exists())

    def test_echo_and_n(self):
        result = self.run_shell("echo one two; echo -n end")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "one two\nend")

    def test_quoted_and_escaped_arguments(self):
        result = self.run_shell("printf '<%s>\\n' 'two words' a\\ b c\\|d")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "<two words>\n<a b>\n<c|d>\n")

    def test_comment_is_ignored(self):
        result = self.run_shell("echo visible # ignored text")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "visible\n")

    def test_and_or_and_list_operators(self):
        result = self.run_shell(
            'false && echo wrong || echo fallback; true && echo "and works"'
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "fallback\nand works\n")

    def test_builtin_test_expressions(self):
        """Проверяет статусы строковых, числовых и файловых выражений."""
        (self.cwd / "sample").write_text("hello")
        cases = {
            "test -z ''": 0, "test -n hello": 0, "test -z hello": 1,
            "test hello = hello": 0, "test hello != hello": 1,
            "test ! hello = world": 0,
            "test 3 -eq 3": 0, "test 3 -ne 3": 1,
            "test 3 -lt 10": 0, "test 3 -le 3": 0,
            "test 10 -gt 3": 0, "test 3 -ge 10": 1,
            "test -e sample": 0, "test -f sample": 0,
            "test -d .": 0, "test -f .": 1, "test -e missing": 1,
            "test -r sample": 0, "test -w sample": 0, "test -x sample": 1,
        }
        for command, status in cases.items():
            with self.subTest(command=command):
                result = self.run_shell(command)
                self.assertEqual(result.returncode, status)
                self.assertEqual(result.stderr, "")

    def test_builtin_test_invalid_expression(self):
        """Проверяет код 2 при неверном выражении."""
        for command in ("test -f", "test 3 -lt nope", "test a = b extra"):
            with self.subTest(command=command):
                result = self.run_shell(command)
                self.assertEqual(result.returncode, 2)
                self.assertIn("test:", result.stderr)

    def test_builtin_test_in_and_or_list(self):
        """Проверяет использование статуса в && и ||."""
        result = self.run_shell("test 3 -lt 10 && echo yes; test -e missing || echo no")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "yes\nno\n")

    def test_builtin_test_negative_numbers(self):
        """Проверяет сравнение отрицательных чисел."""
        self.assertEqual(self.run_shell("test -3 -lt 0").returncode, 0)

    def test_ulimit_reports_soft_limits(self):
        """Проверяет вывод мягких лимитов в нужных единицах."""
        for option, limit, divisor in (
            ("-n", resource.RLIMIT_NOFILE, 1),
            ("-t", resource.RLIMIT_CPU, 1),
            ("-v", resource.RLIMIT_AS, 1024),
        ):
            with self.subTest(option=option):
                soft, _ = resource.getrlimit(limit)
                expected = "unlimited" if soft == resource.RLIM_INFINITY else str(soft // divisor)
                result = self.run_shell(f"ulimit {option}")
                self.assertEqual(result.returncode, 0)
                self.assertEqual(result.stdout.strip(), expected)
                self.assertEqual(result.stderr, "")

    def test_ulimit_sets_and_inherits_limit(self):
        """Проверяет установку лимита и его наследование дочерним процессом."""
        _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        limit = 64
        if hard != resource.RLIM_INFINITY:
            limit = min(limit, hard)
        result = self.run_shell(
            f"ulimit -n {limit}; ulimit -n; sh -c 'ulimit -n'"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, f"{limit}\n{limit}\n")
        self.assertEqual(result.stderr, "")

    def test_ulimit_invalid_arguments(self):
        """Проверяет диагностику при неверных аргументах и переполнении."""
        for command in (
            "ulimit",
            "ulimit -z",
            "ulimit -n -1",
            "ulimit -n ''",
            "ulimit -n ' -1'",
            "ulimit -n abc",
            "ulimit -n 64 extra",
            "ulimit -v 18014398509481984",
        ):
            with self.subTest(command=command):
                result = self.run_shell(command)
                self.assertEqual(result.returncode, 1)
                self.assertIn("ulimit:", result.stderr)

    def test_let_arithmetic_and_assignments(self):
        """Проверяет приоритеты и составные присваивания."""
        result = self.run_shell("let 'a=b=2+3*4' 'a-=2' 'a/=3' 'a%=3'; echo $a $b")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "1 14\n")
        self.assertEqual(result.stderr, "")

    def test_let_short_circuit(self):
        """Проверяет пропуск правой части у && и ||."""
        result = self.run_shell("set x 0; let '0 && (x=1)' '1 || (x=2)'; echo $x")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "0\n")

    def test_let_status_and_errors(self):
        """Проверяет статус последнего выражения и ошибки."""
        for command, status, has_error in (
            ("let '1' '0'", 1, False),
            ("let '0' '1'", 0, False),
            ("let '3/0'", 1, True),
            ("let '1 2'", 1, True),
            ("let 'x='", 1, True),
            ("let '1=2'", 1, True),
            ("let", 1, True),
        ):
            with self.subTest(command=command):
                result = self.run_shell(command)
                self.assertEqual(result.returncode, status)
                self.assertEqual(bool(result.stderr), has_error)

    def test_let_large_integers_and_comparisons(self):
        """Проверяет 64-битные числа и логические операции."""
        result = self.run_shell("let 'x=-9000000000000000000' 'y=!(3>=4) && 2!=3'; echo $x $y")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "-9000000000000000000 1\n")
        self.assertEqual(result.stderr, "")

    def test_let_operator_values(self):
        """Проверяет значения операторов и их приоритеты."""
        cases = {
            "8-3-2": 3,
            "24/4/2": 3,
            "17%5": 2,
            "2+3*4": 14,
            "(2+3)*4": 20,
            "-5 + +2": -3,
            "!0": 1,
            "!7": 0,
            "3<4": 1,
            "4<=4": 1,
            "4>5": 0,
            "5>=5": 1,
            "2==2": 1,
            "2!=2": 0,
            "1 || 0 && 0": 1,
            "1 && 0 || 1": 1,
            "-7/3": -2,
            "-7%3": -1,
        }
        for expression, expected in cases.items():
            with self.subTest(expression=expression):
                result = self.run_shell(f"let 'value={expression}'; echo $value")
                self.assertEqual(result.returncode, 0)
                self.assertEqual(result.stdout, f"{expected}\n")
                self.assertEqual(result.stderr, "")

    def test_let_compound_assignments(self):
        """Проверяет все составные присваивания и чтение переменной."""
        result = self.run_shell(
            "let 'x=10' 'x+=5' 'x-=3' 'x*=4' 'x/=3' 'x%=5'; echo $x"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "1\n")
        self.assertEqual(result.stderr, "")

    def test_let_unset_variable_and_short_circuit(self):
        """Неустановленная переменная равна 0, пропущенная ветка не делится на ноль."""
        result = self.run_shell(
            "unset MYSH_LET_UNSET; "
            "let 'x=MYSH_LET_UNSET+2' '0 && (1/0)' '1 || (1%0)'; echo $x"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "2\n")
        self.assertEqual(result.stderr, "")

    def test_let_invalid_expressions(self):
        """Проверяет ошибочные выражения и деление с остатком на ноль."""
        for expression in ("", "(1+2", "2+)", "x=1=2", "1%0", "x@", "2 3"):
            with self.subTest(expression=expression):
                result = self.run_shell(f"let '{expression}'")
                self.assertEqual(result.returncode, 1)
                self.assertIn("let:", result.stderr)

    def test_group_runs_in_current_shell(self):
        """Группа сохраняет изменения текущего каталога."""
        result = self.run_shell("{ cd /; }; pwd")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "/\n")

    def test_group_redirections_and_status(self):
        """Проверяет перенаправление группы и статус последней команды."""
        result = self.run_shell("{ echo one; echo two; } > output; cat output")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "one\ntwo\n")
        result = self.run_shell("{ false; }")
        self.assertEqual(result.returncode, 1)

    def test_group_in_pipeline_and_background(self):
        """Проверяет группу в конвейере и в фоне."""
        result = self.run_shell("echo hello | { cat; }")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "hello\n")
        result = self.run_shell("{ echo background > output; } & wait; cat output")
        self.assertEqual(result.returncode, 0)
        self.assertIn("background\n", result.stdout)

    def test_nested_and_multiline_groups(self):
        """Проверяет вложенность, переносы строк и комментарии."""
        command = "{\n# comment\n{ echo one; }\necho two\n}\n"
        for result in (self.run_shell(command), self.run_shell(stdin=command)):
            self.assertEqual(result.returncode, 0)
            self.assertEqual(result.stdout, "one\ntwo\n")

    def test_group_requires_separator_and_unquoted_braces(self):
        """Проверяет разделитель перед } и обычные аргументы со скобками."""
        result = self.run_shell("{ echo hello }")
        self.assertEqual(result.returncode, 2)
        self.assertIn("syntax error", result.stderr)
        result = self.run_shell('echo { "}"')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "{ }\n")
        result = subprocess.run(
            [str(self.shell), "--dump-ast", "-c", r"\{"],
            cwd=self.cwd, capture_output=True, text=True, timeout=10,
        )
        self.assertEqual(result.returncode, 0)
        self.assertIn("NODE_SIMPLE", result.stdout)

    def test_pipeline_runs_all_stages_and_returns_last_status(self):
        """Проверяет передачу данных через несколько стадий и статус последней."""
        result = self.run_shell("printf 'a\\nb\\n' | cat | wc -l")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout.strip(), "2")

        failed_last_stage = self.run_shell("true | false")
        self.assertEqual(failed_last_stage.returncode, 1)

    def test_two_stage_pipeline_preserves_data_without_final_newline(self):
        """Проверяет простой конвейер из двух команд и данные без финального LF."""
        result = self.run_shell("printf 'first\\nlast' | cat")

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "first\nlast")

    def test_long_pipeline_passes_data_through_each_stage(self):
        """Проверяет длинный конвейер, где каждая команда преобразует поток."""
        result = self.run_shell(
            "printf 'pear\\napple\\nplum\\n' | cat | sort | head -n 2 | tr a-z A-Z"
        )

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "APPLE\nPEAR\n")

    def test_pipeline_handles_early_reader_exit(self):
        """Проверяет, что раннее завершение head не оставляет конвейер висеть."""
        result = self.run_shell("yes x | head -n 5 | wc -l")

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout.strip(), "5")

    def test_background_child_resets_inherited_ignored_sigint(self):
        """Проверяет, что внешний процесс не наследует SIG_IGN от оболочки."""
        command = "sleep 30 & sleep 0.2; kill -INT %+; wait %+"

        def ignore_sigint_before_exec():
            signal.signal(signal.SIGINT, signal.SIG_IGN)

        result = subprocess.run(
            [str(self.shell), "-c", command],
            cwd=self.cwd,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=3,
            preexec_fn=ignore_sigint_before_exec,
        )

        # wait возвращает 128 + SIGINT, если sleep получил сигнал по умолчанию.
        self.assertEqual(result.returncode, 128 + signal.SIGINT)

    def test_pipeline_redirection_overrides_pipe_for_command_stdout(self):
        """Проверяет порядок: собственный stdout команды уходит в файл, а не в pipe."""
        result = self.run_shell(
            "printf 'saved\\n' > own-output.txt | cat; cat < own-output.txt"
        )

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "saved\n")
        self.assertEqual((self.cwd / "own-output.txt").read_text(), "saved\n")

    def test_pipeline_status_can_control_and_or_list(self):
        """Проверяет использование статуса последней стадии в && и ||."""
        result = self.run_shell(
            "true | true && echo pipeline-ok; false | true || echo wrong"
        )

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "pipeline-ok\n")

    def test_pipe_stderr(self):
        result = self.run_shell("sh -c 'echo out; echo err >&2' |& cat")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "out\nerr\n")

    def test_pipe_stderr_follows_command_redirections(self):
        result = self.run_shell(
            "sh -c 'echo out; echo err >&2' > own.txt |& cat; cat own.txt"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "out\nerr\n")
        self.assertEqual((self.cwd / "own.txt").read_text(), "out\nerr\n")

    def test_input_output_and_append_redirections(self):
        (self.cwd / "input.txt").write_text("from file\n")
        result = self.run_shell(
            "cat < input.txt; echo first > output.txt; echo second >> output.txt; cat output.txt"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "from file\nfirst\nsecond\n")

    def test_combined_output_redirections(self):
        result = self.run_shell(
            "sh -c 'echo out; echo err >&2' &> both.txt; cat both.txt"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "out\nerr\n")

    def test_combined_append_redirection(self):
        result = self.run_shell(
            "echo first &>> both.txt; echo second &>> both.txt; cat both.txt"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "first\nsecond\n")

    def test_read_write_redirection_reads_file(self):
        """<> открывает существующий файл для чтения без его обрезания."""
        path = self.cwd / "read-write.txt"
        path.write_text("original\n")

        result = self.run_shell("sh -c 'cat >&2' <> read-write.txt")

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr, "original\n")
        self.assertEqual(path.read_text(), "original\n")

    @unittest.expectedFailure
    def test_read_write_redirection_keeps_stdout_unchanged(self):
        """<> не должно связывать стандартный вывод с файлом."""
        path = self.cwd / "read-write.txt"
        path.write_text("original\n")

        result = self.run_shell("sh -c 'printf marker' <> read-write.txt")

        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "marker")
        self.assertEqual(path.read_text(), "original\n")

    def test_redirection_mode_respects_umask(self):
        result = self.run_shell("umask 000; echo content > mode.txt")
        self.assertEqual(result.returncode, 0)
        self.assertEqual((self.cwd / "mode.txt").stat().st_mode & 0o777, 0o666)

    def test_multiline_pipeline_and_quoted_newline(self):
        result = self.run_shell(
            stdin="printf '<%s>\\n' 'line one\nline two'\nprintf x |\ncat\n"
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "<line one\nline two>\nx")

    def test_multiline_subshell_and_scope(self):
        result = self.run_shell(stdin="(\ncd /tmp; pwd\n)\npwd\n")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(
            result.stdout,
            str(pathlib.Path("/tmp").resolve()) + "\n" + str(self.cwd.resolve()) + "\n",
        )

    def test_subshell_does_not_repeat_parent_stdout_buffer(self):
        """Проверяет, что fork subshell не сбрасывает повторно буфер родителя."""
        result = self.run_shell(
            stdin=(
                "echo before-subshell\n"
                "(\n"
                "echo inside-subshell\n"
                ")\n"
                "echo after-subshell\n"
            )
        )

        self.assertEqual(result.returncode, 0)
        self.assertEqual(
            result.stdout,
            "before-subshell\ninside-subshell\nafter-subshell\n",
        )

    def test_syntax_error_in_noninteractive_input_returns_two(self):
        result = self.run_shell(stdin="echo before |\n")
        self.assertEqual(result.returncode, 2)
        self.assertNotEqual(result.stderr, "")

    def assert_time_report(self, stderr):
        """Проверяет формат трёх строк отчёта time."""
        for name in ("real", "user", "sys"):
            self.assertRegex(stderr, rf"(?m)^{name}\s+\d+m\d+\.\d{{3}}s$")

    def test_time_pipeline_reports_to_stderr(self):
        """Измеряется весь конвейер, его вывод остаётся в stdout."""
        result = self.run_shell("time printf abc | cat")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "abc")
        self.assert_time_report(result.stderr)

    def test_time_preserves_pipeline_status(self):
        """Статус определяется последней командой конвейера."""
        result = self.run_shell("time true | false")
        self.assertEqual(result.returncode, 1)
        self.assert_time_report(result.stderr)

    def test_time_negated_pipeline(self):
        """time ! возвращает инвертированный статус конвейера."""
        result = self.run_shell("time ! false | true")
        self.assertEqual(result.returncode, 1)
        self.assert_time_report(result.stderr)

    def test_time_subshell(self):
        """Время охватывает обе команды внутри скобок."""
        result = self.run_shell("time (sleep 0.1; printf done)")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "done")
        self.assert_time_report(result.stderr)
        match = re.search(r"(?m)^real\s+(\d+)m(\d+)\.(\d{3})s$", result.stderr)
        self.assertIsNotNone(match)
        minutes, seconds, milliseconds = map(int, match.groups())
        self.assertGreaterEqual(minutes * 60 + seconds + milliseconds / 1000, 0.08)

    def test_time_is_ordinary_word_in_arguments(self):
        """В аргументах time остаётся обычным словом."""
        result = self.run_shell("echo time")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "time\n")
        self.assertEqual(result.stderr, "")

    def test_quoted_time_is_not_reserved(self):
        """Кавычки отменяют значение зарезервированного слова."""
        result = subprocess.run(
            [str(self.shell), "--dump-ast", "-c", "'time' echo hello"],
            cwd=self.cwd, capture_output=True, text=True, timeout=10,
        )
        self.assertEqual(result.returncode, 0)
        self.assertIn("NODE_SIMPLE", result.stdout)
        self.assertNotIn("NODE_TIME", result.stdout)

    def test_time_background_wait(self):
        """Фоновый конвейер выдаёт отчёт после завершения."""
        result = self.run_shell("time printf done | cat & wait")
        self.assertEqual(result.returncode, 0)
        self.assertIn("done", result.stdout)
        self.assert_time_report(result.stderr)

    def test_exec_replaces_shell(self):
        result = self.run_shell("exec printf replaced")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "replaced")

    def test_exec_without_command_keeps_redirection(self):
        result = self.run_shell("exec > persistent.txt\necho saved")
        self.assertEqual(result.returncode, 0)
        self.assertEqual((self.cwd / "persistent.txt").read_text(), "saved\n")

    def test_exit_without_argument_uses_last_status(self):
        result = self.run_shell("false; exit")
        self.assertEqual(result.returncode, 1)

    def test_external_command_error_statuses(self):
        missing = self.run_shell("command_that_does_not_exist")
        self.assertEqual(missing.returncode, 127)

        not_executable = self.cwd / "not-executable"
        not_executable.write_text("#!/bin/sh\necho should-not-run\n")
        not_executable.chmod(0o644)
        denied = self.run_shell("./not-executable")
        self.assertEqual(denied.returncode, 126)


if __name__ == "__main__":
    unittest.main()
