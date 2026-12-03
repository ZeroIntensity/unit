import unittest
from typing import Any
import io

import unit


class BasicTests(unittest.TestCase):
    def make_procedure(self) -> unit.Procedure:
        return unit.Procedure(self.id())

    def compile_and_run(self, procedure: unit.Procedure, expected: Any, *args: Any):
        procedure.optimize_translation = False
        super_unoptimized_function = procedure.compile().jit()
        self.assertEqual(super_unoptimized_function(*args), expected)

        procedure.optimize_translation = True
        unoptimized_function = procedure.compile().jit()
        self.assertEqual(unoptimized_function(*args), expected)

        procedure.optimize_translation = False
        procedure.optimize()
        optimized_function = procedure.compile().jit()
        self.assertEqual(optimized_function(*args), expected)

        procedure.optimize_translation = True
        super_optimized_function = procedure.compile().jit()
        self.assertEqual(super_optimized_function(*args), expected)

    def test_return_constant(self):
        proc = self.make_procedure()

        proc.load_int8(42)
        proc.return_value()

        self.compile_and_run(proc, 42)

    def test_return_negative(self):
        proc = self.make_procedure()

        proc.load_int16(-1)
        proc.return_value()

        self.compile_and_run(proc, -1)

    def test_return_large(self):
        proc = self.make_procedure()
        proc.load_uint64(2**40)
        proc.return_value()
        self.compile_and_run(proc, 2**40)

    def test_add(self):
        proc = self.make_procedure()

        proc.load_int32(10)
        proc.load_uint8(20)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 30)

    def test_add_negative(self):
        proc = self.make_procedure()

        proc.load_int64(-5)
        proc.load_uint16(3)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, -2)

    def test_subtract(self):
        proc = self.make_procedure()

        proc.load_uint32(10)
        proc.load_int64(20)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 30)

    def test_subtract_negative_result(self):
        proc = self.make_procedure()

        proc.load_int64(5)
        proc.load_int64(10)
        proc.subtract()
        proc.return_value()

        self.compile_and_run(proc, -5)

    def test_mul(self):
        proc = self.make_procedure()

        proc.load_int64(5)
        proc.load_int64(10)
        proc.multiply()
        proc.return_value()

        self.compile_and_run(proc, 50)

    def test_multiply_by_zero(self):
        proc = self.make_procedure()

        proc.load_int64(100)
        proc.load_int64(0)
        proc.multiply()
        proc.return_value()

        self.compile_and_run(proc, 0)

    def test_multiply_negatives(self):
        proc = self.make_procedure()

        proc.load_int64(-3)
        proc.load_int64(-4)
        proc.multiply()
        proc.return_value()

        self.compile_and_run(proc, 12)

    def test_divide(self):
        proc = self.make_procedure()

        proc.load_int64(20)
        proc.load_int64(10)
        proc.divide()
        proc.return_value()

        self.compile_and_run(proc, 2)

    def test_divide_truncates(self):
        proc = self.make_procedure()

        proc.load_int64(7)
        proc.load_int64(2)
        proc.divide()
        proc.return_value()

        self.compile_and_run(proc, 3)

    def test_modulo(self):
        proc = self.make_procedure()

        proc.load_int64(5)
        proc.load_int64(2)
        proc.modulo()
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_chained_arithmetic(self):
        # (2 + 3) * 4 = 20
        proc = self.make_procedure()

        proc.load_int64(2)
        proc.load_int64(3)
        proc.add()
        proc.load_int64(4)
        proc.multiply()
        proc.return_value()

        self.compile_and_run(proc, 20)

    def test_complex_expression(self):
        # (10 - 3) * (4 + 2) = 42
        proc = self.make_procedure()

        proc.load_int64(10)
        proc.load_int64(3)
        proc.subtract()
        proc.load_int64(4)
        proc.load_int64(2)
        proc.add()
        proc.multiply()
        proc.return_value()

        self.compile_and_run(proc, 42)

    def test_pop(self):
        proc = self.make_procedure()

        proc.load_int64(99)
        proc.load_int64(42)
        proc.pop()
        proc.return_value()

        self.compile_and_run(proc, 99)

    def test_copy_0(self):
        proc = self.make_procedure()

        proc.load_int64(5)
        proc.copy(0)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 10)

    def test_copy_1(self):
        proc = self.make_procedure()

        proc.load_int64(10)
        proc.load_int64(20)
        # [10, 20]

        proc.copy(1)
        # [10, 20, 10]
        proc.subtract()
        # [10, 10]
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 20)

    def test_swap(self):
        proc = self.make_procedure()

        proc.load_int64(20)
        proc.load_int64(10)
        # [20, 10]

        proc.swap(1)
        # [10, 20]

        proc.subtract()
        proc.return_value()

        self.compile_and_run(proc, -10)

    def test_locals(self):
        proc = self.make_procedure()

        proc.load_int64(42)
        proc.store_local(0)

        proc.load_int64(24)
        proc.store_local(0)

        proc.load_local(0)
        proc.return_value()

        self.compile_and_run(proc, 24)

    def test_single_argument(self):
        proc = self.make_procedure()

        proc.load_argument(0)
        proc.return_value()

        self.compile_and_run(proc, 99, 99)

    def test_two_arguments_add(self):
        proc = self.make_procedure()

        proc.load_argument(0)
        proc.load_argument(1)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 30, 10, 20)

    def test_argument_order(self):
        proc = self.make_procedure()

        proc.load_argument(0)
        proc.load_argument(1)
        proc.subtract()
        proc.return_value()

        self.compile_and_run(proc, 7, 10, 3)

    def test_arguments_with_math(self):
        proc = self.make_procedure()

        proc.load_argument(0)  # 2
        proc.load_int64(5)
        proc.multiply()  # 10

        proc.load_argument(1)  # 3
        proc.add()

        proc.return_value()

        self.compile_and_run(proc, 13, 2, 3)

    def test_compare_equal_true(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(5)
        proc.compare_equal()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_compare_equal_false(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(6)
        proc.compare_equal()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 0)

    def test_compare_not_equal(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(6)
        proc.compare_not_equal()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_compare_less(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(3)
        proc.load_int64(5)
        proc.compare_less()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_compare_less_equal(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(5)
        proc.compare_less_equal()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_compare_greater(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(10)
        proc.load_int64(5)
        proc.compare_greater()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_compare_greater_equal(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(5)
        proc.compare_greater_equal()
        proc.jump_if_true(end)

        proc.load_int64(0)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(1)
        proc.return_value()

        self.compile_and_run(proc, 1)

    def test_jump_if_false(self):
        proc = self.make_procedure()
        end = proc.create_jump_label("end")

        proc.load_int64(5)
        proc.load_int64(6)
        proc.compare_equal()
        proc.jump_if_false(end)

        proc.load_int64(99)
        proc.return_value()

        proc.use_label(end)
        proc.load_int64(42)
        proc.return_value()

        self.compile_and_run(proc, 42)

    def test_unconditional_jump(self):
        proc = self.make_procedure()
        skip = proc.create_jump_label("skip")
        proc.jump(skip)
        proc.load_int64(99)
        proc.return_value()

        proc.use_label(skip)
        proc.load_int64(42)
        proc.return_value()

        self.compile_and_run(proc, 42)

    def test_countdown_loop(self):
        # sum = 0; i = 5; while (i != 0) { sum += i; i -= 1; } return sum
        proc = self.make_procedure()
        loop = proc.create_jump_label("loop")
        end = proc.create_jump_label("end")

        proc.load_int64(0)
        proc.store_local(0)
        proc.load_int64(5)
        proc.store_local(1)

        proc.use_label(loop)
        proc.load_local(1)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_true(end)

        proc.load_local(0)
        proc.load_local(1)
        proc.add()
        proc.store_local(0)

        proc.load_local(1)
        proc.load_int64(1)
        proc.subtract()
        proc.store_local(1)

        proc.jump(loop)

        proc.use_label(end)
        proc.load_local(0)
        proc.return_value()

        self.compile_and_run(proc, 15)

    def test_nested_loops(self):
        # outer = 3, inner runs 4 times each = 12 total iterations
        proc = self.make_procedure()
        outer = proc.create_jump_label("outer")
        inner = proc.create_jump_label("inner")
        end_inner = proc.create_jump_label("end_inner")
        end_outer = proc.create_jump_label("end_outer")

        proc.load_int64(0)
        proc.store_local(2)
        proc.load_int64(3)
        proc.store_local(0)

        proc.use_label(outer)
        proc.load_local(0)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_true(end_outer)

        proc.load_int64(4)
        proc.store_local(1)

        proc.use_label(inner)
        proc.load_local(1)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_true(end_inner)

        proc.load_local(2)
        proc.load_int64(1)
        proc.add()
        proc.store_local(2)

        proc.load_local(1)
        proc.load_int64(1)
        proc.subtract()
        proc.store_local(1)

        proc.jump(inner)

        proc.use_label(end_inner)
        proc.load_local(0)
        proc.load_int64(1)
        proc.subtract()
        proc.store_local(0)

        proc.jump(outer)

        proc.use_label(end_outer)
        proc.load_local(2)
        proc.return_value()

        self.compile_and_run(proc, 12)

    def test_stack_value_across_loop(self):
        proc = self.make_procedure()
        loop = proc.create_jump_label("loop")
        end = proc.create_jump_label("end")

        proc.load_int64(10)
        proc.store_local(0)

        proc.use_label(loop)
        proc.load_local(0)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_true(end)

        proc.load_local(0)
        proc.load_int64(1)
        proc.subtract()
        proc.store_local(0)

        proc.jump(loop)

        proc.use_label(end)
        proc.load_local(0)
        proc.return_value()

        self.compile_and_run(proc, 0)

    # FIXME: Failing
    def notest_if_else_merge(self):
        proc = self.make_procedure()
        else_label = proc.create_jump_label("else")
        end = proc.create_jump_label("end")

        proc.load_argument(0)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_false(else_label)

        proc.load_int64(10)
        proc.store_local(0)
        proc.jump(end)

        proc.use_label(else_label)
        proc.load_int64(20)
        proc.store_local(0)

        proc.use_label(end)
        proc.load_local(0)
        proc.return_value()

        self.compile_and_run(proc, 10, 0)
        self.compile_and_run(proc, 20, 1)

    def test_call_name(self):
        # abs(-42) = 42
        proc = self.make_procedure()
        proc.load_int64(-42)
        proc.call_name("abs", 1)
        proc.return_value()
        self.compile_and_run(proc, 42)

    def test_call_name_str(self):
        proc = self.make_procedure()

        proc.load_string("hello")
        proc.call_name("strlen", 1)
        proc.return_value()

        self.compile_and_run(proc, 5)

    def test_call_procedure(self):
        target = unit.Procedure("increment")
        target.load_argument(0)
        target.load_int64(1)
        target.add()
        target.return_value()

        proc = self.make_procedure()
        proc.load_int64(41)
        proc.call_procedure(target, 1)
        proc.return_value()
        del target

        self.compile_and_run(proc, 42)

    def test_load_argument_after_call(self):
        proc = self.make_procedure()
        proc.load_argument(1)
        proc.call_name("abs", 1)
        proc.pop()
        proc.load_argument(0)
        proc.return_value()

        self.compile_and_run(proc, 37, 37, -5)

    @unittest.skipUnless(
        unit.Platform.host().architecture == "aarch64",
        "requires AArch64 stack arguments",
    )
    def test_aarch64_stack_arguments_and_locals(self):
        count = 80
        child = unit.Procedure(
            "stack_argument_sum", inlining="never", optimize_translation=False
        )
        for argument in range(count):
            child.load_argument(argument)
        for _ in range(count - 1):
            child.add()
        child.return_value()

        proc = self.make_procedure()
        proc.load_argument(0)
        proc.store_local(0)
        proc.address_of(0)
        proc.store_local(1)
        proc.load_local(0)
        for argument in range(1, count + 1):
            proc.load_int64(argument)
        proc.call_procedure(child, count)
        proc.add()
        # A later, smaller call must not shrink the shared outgoing argument area.
        proc.load_int64(-17)
        proc.call_name("abs", 1)
        proc.pop()
        proc.load_local(1)
        proc.read_bytes(8)
        proc.add()
        proc.return_value()

        self.compile_and_run(proc, 2000 + sum(range(1, count + 1)), 1000)

    def test_load_int64_rejects_string(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.load_int64("hello")  # type: ignore

    def test_load_int64_rejects_float(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.load_int64(3.14)  # type: ignore

    def test_load_int64_rejects_none(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.load_int64(None)  # type: ignore

    def test_call_name_rejects_int_name(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.call_name(42, 1)  # type: ignore

    def test_call_name_rejects_negative_nargs(self):
        proc = self.make_procedure()
        with self.assertRaises((ValueError, OverflowError)):
            proc.call_name("foo", -1)  # type: ignore

    def test_load_string_rejects_int(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.load_string(42)  # type: ignore

    def test_create_jump_label_rejects_int(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.create_jump_label(42)  # type: ignore

    def test_procedure_rejects_int_name(self):
        with self.assertRaises(TypeError):
            unit.Procedure(42)  # type: ignore

    def test_copy_rejects_string(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.copy("hello")  # type: ignore

    def test_load_argument_rejects_string(self):
        proc = self.make_procedure()
        with self.assertRaises(TypeError):
            proc.load_argument("hello")  # type: ignore

    # FIXME: Failing
    def notest_many_locals(self):
        proc = self.make_procedure()
        n = 200
        for i in range(n):
            proc.load_int64(i)
            proc.store_local(i)

        proc.load_int64(0)
        for i in range(n):
            proc.load_local(i)
            proc.add()
        proc.return_value()
        self.compile_and_run(proc, sum(range(n)))

    def test_deep_stack(self):
        proc = self.make_procedure()
        # Push 10 values, add them all
        for i in range(1, 11):
            proc.load_int64(i)
        for _ in range(9):
            proc.add()
        proc.return_value()
        self.compile_and_run(proc, 55)

    def test_multiple_returns(self):
        proc = self.make_procedure()
        early = proc.create_jump_label("early")

        proc.load_argument(0)
        proc.load_int64(0)
        proc.compare_less()
        proc.jump_if_true(early)

        proc.load_argument(0)
        proc.return_value()

        proc.use_label(early)
        proc.load_int64(-1)
        proc.return_value()

        self.compile_and_run(proc, 5, 5)
        self.compile_and_run(proc, -1, -3)

    def test_absolute_value(self):
        proc = self.make_procedure()
        positive = proc.create_jump_label("positive")

        proc.load_argument(0)
        proc.load_int64(0)
        proc.compare_greater_equal()
        proc.jump_if_true(positive)

        proc.load_int64(0)
        proc.load_argument(0)
        proc.subtract()
        proc.return_value()

        proc.use_label(positive)
        proc.load_argument(0)
        proc.return_value()

        self.compile_and_run(proc, 5, 5)
        self.compile_and_run(proc, 5, -5)
        self.compile_and_run(proc, 0, 0)

    def test_power_of_two(self):
        proc = self.make_procedure()
        loop = proc.create_jump_label("loop")
        end = proc.create_jump_label("end")

        proc.load_int64(1)
        proc.store_local(0)
        proc.load_argument(0)
        proc.store_local(1)

        proc.use_label(loop)
        proc.load_local(1)
        proc.load_int64(0)
        proc.compare_equal()
        proc.jump_if_true(end)

        proc.load_local(0)
        proc.load_int64(2)
        proc.multiply()
        proc.store_local(0)

        proc.load_local(1)
        proc.load_int64(1)
        proc.subtract()
        proc.store_local(1)

        proc.jump(loop)

        proc.use_label(end)
        proc.load_local(0)
        proc.return_value()

        self.compile_and_run(proc, 1, 0)
        self.compile_and_run(proc, 2, 1)
        self.compile_and_run(proc, 1024, 10)

    def test_mixed_external_and_procedure_calls(self):
        child = unit.Procedure("mixed_call_child", inlining="never")
        child.load_int64(37)
        child.return_value()

        proc = self.make_procedure()
        proc.load_string("hello")
        proc.call_name("strlen", 1)
        proc.call_procedure(child, 0)
        proc.add()
        proc.return_value()
        self.compile_and_run(proc, 42)

    def test_recursive_procedure(self):
        proc = self.make_procedure()
        base = proc.create_jump_label("base")
        proc.load_argument(0)
        proc.load_int64(1)
        proc.compare_less_equal()
        proc.jump_if_true(base)

        proc.load_argument(0)
        proc.copy(0)
        proc.load_int64(1)
        proc.subtract()
        proc.call_procedure(proc, 1)
        proc.multiply()
        proc.return_value()

        proc.use_label(base)
        proc.load_int64(1)
        proc.return_value()
        self.compile_and_run(proc, 120, 5)

    def test_aarch64_compiles(self):
        proc = self.make_procedure()
        proc.load_int64(42)
        proc.return_value()
        for abi in ("systemv", "apple", "win64"):
            with self.subTest(abi=abi):
                platform = unit.Platform(architecture="aarch64", abi=abi)
                compiled = proc.compile(platform=platform)
                if platform == unit.Platform.host():
                    self.assertEqual(compiled.jit()(), 42)
                else:
                    with self.assertRaises(unit.UnsupportedPlatform):
                        compiled.jit()

    def test_mach_o_fails(self):
        proc = self.make_procedure()
        compiled = proc.compile()

        with self.assertRaises(unit.UnsupportedPlatform):
            compiled.write_object_file("test.o", "macho")

    def test_print_helpers(self):
        proc = self.make_procedure()

        proc.load_string("%d")
        proc.load_int64(40)
        proc.load_int64(2)
        proc.add()
        proc.call_name("printf", 2)
        proc.pop()

        proc.optimize()

        buffer = io.StringIO()
        proc.print_instructions(file=buffer)
        self.assertIn("i64(42)", buffer.getvalue())

        buffer = io.StringIO()
        compiled = proc.compile()
        compiled.print_translation(file=buffer)
        self.assertIn("i64(42)", buffer.getvalue())


if __name__ == "__main__":
    unittest.main()
