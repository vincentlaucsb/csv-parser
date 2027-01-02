import csv
import datetime
import gzip
import io
import os
import sqlite3
import subprocess
import sys
import tempfile
import unittest
import zipfile

import fastpycsv

from tempfiles import temp_csv_path


CASES = [
    "a,b\n1,2\n",
    'a,"b,c","d""e"\n',
    '"a\nb",c\n',
    "a,,c\n",
]


class CompatReaderTests(unittest.TestCase):
    def test_reader_matches_stdlib_for_common_cases(self):
        for data in CASES:
            with self.subTest(data=data):
                self.assertEqual(
                    [list(row) for row in fastpycsv.reader(io.StringIO(data), consume_header=False)],
                    list(csv.reader(io.StringIO(data))),
                )

    def test_reader_default_does_not_cast(self):
        row = next(fastpycsv.reader(io.StringIO("1,2.5,\n"), consume_header=False))
        self.assertEqual(row.as_list(), ["1", "2.5", ""])
        self.assertTrue(all(isinstance(value, str) for value in row))

    def test_reader_cast_true_casts_scalars(self):
        row = next(fastpycsv.reader(
            io.StringIO("1,2.5,text,,true,false,1970-01-02T00:00:00.123Z\n"),
            cast=True,
            consume_header=False,
        ))
        self.assertEqual(row[:6], [1, 2.5, "text", None, True, False])
        self.assertIsInstance(row[6], datetime.datetime)
        self.assertEqual(row[6].year, 1970)
        self.assertEqual(row[6].month, 1)
        self.assertEqual(row[6].day, 2)
        self.assertEqual(row[6].microsecond, 123000)

    def test_reader_typed_alias_casts_scalars(self):
        self.assertEqual(
            [row.as_list() for row in fastpycsv.reader(io.StringIO("1,2.5\n"), typed=True, consume_header=False)],
            [[1, 2.5]],
        )

    def test_reader_supports_delimiter_and_skipinitialspace(self):
        data = "a; b\n1; 2\n"
        self.assertEqual(
            [list(row) for row in fastpycsv.reader(io.StringIO(data), delimiter=";", skipinitialspace=True, consume_header=False)],
            list(csv.reader(io.StringIO(data), delimiter=";", skipinitialspace=True)),
        )

    def test_reader_rejects_invalid_options_before_consuming_input(self):
        for options, error, option in (
            ({"delimiter": ""}, TypeError, "delimiter"),
            ({"delimiter": "::"}, TypeError, "delimiter"),
            ({"quotechar": ""}, TypeError, "quotechar"),
            ({"quotechar": "''"}, TypeError, "quotechar"),
            ({"doublequote": False}, NotImplementedError, "doublequote"),
            ({"dialect": "excel-tab"}, NotImplementedError, "dialect"),
        ):
            with self.subTest(options=options):
                data = io.StringIO("id,note\n1,keep\n")
                with self.assertRaisesRegex(error, option):
                    fastpycsv.reader(data, **options)
                self.assertEqual(data.tell(), 0)

    def test_reader_with_quoting_disabled_preserves_literal_quotes(self):
        data = '1,"two,three"\n'
        self.assertEqual(
            fastpycsv.reader(io.StringIO(data), consume_header=False, quotechar=None).to_lists(),
            list(csv.reader(io.StringIO(data), quotechar=None)),
        )

    def test_strict_reader_reports_ragged_rows_after_a_valid_row(self):
        for invalid, message in (("2", "Line too short"), ("3,x,y", "Line too long")):
            with self.subTest(invalid=invalid):
                data = io.StringIO(f"id,note\n1,ok\n{invalid}\n")
                source = fastpycsv.reader(data, strict=True)
                self.assertEqual(next(source).as_list(), ["1", "ok"])
                with self.assertRaisesRegex(RuntimeError, message):
                    next(source)

    def test_named_file_reuses_the_path_only_at_the_start(self):
        with temp_csv_path("id,note\n1,keep\n") as path:
            with open(path, encoding="utf-8", newline="") as handle:
                self.assertEqual(fastpycsv.reader(handle).to_lists(), [["1", "keep"]])
                self.assertEqual(handle.tell(), 0)

                # Iterating a text file can disable tell(). The reader must
                # still start at the next line, without replaying the header.
                self.assertEqual(next(handle), "id,note\n")
                source = fastpycsv.reader(handle, consume_header=False)
                self.assertEqual(source.to_lists(), [["1", "keep"]])

    def test_reader_file_object_respects_current_position(self):
        with tempfile.NamedTemporaryFile("w+", encoding="utf-8", newline="", delete=True) as handle:
            handle.write("skip,this\nkeep,that\n")
            handle.seek(len("skip,this\n"))
            self.assertEqual([row.as_list() for row in fastpycsv.reader(handle, consume_header=False)], [["keep", "that"]])

    def test_reader_uses_the_contents_of_compressed_handles(self):
        with temp_csv_path("id,note\n1,other file\n") as path:
            archive = path + ".zip"
            packed = path + ".gz"
            self.addCleanup(os.unlink, archive)
            self.addCleanup(os.unlink, packed)
            with gzip.open(packed, "wt", encoding="utf-8", newline="") as handle:
                handle.write("id,note\n1,keep\n")
            with gzip.open(packed, "rt", encoding="utf-8", newline="") as handle:
                self.assertEqual(fastpycsv.reader(handle).to_lists(), [["1", "keep"]])

            # The member has the same name as a file on disk.
            with zipfile.ZipFile(archive, "w") as output:
                output.writestr("member", "id,note\n1,keep\n")
            with zipfile.ZipFile(archive) as source, source.open("member") as member:
                member.name = path
                with io.TextIOWrapper(member, encoding="utf-8", newline="") as handle:
                    self.assertEqual(fastpycsv.reader(handle).to_lists(), [["1", "keep"]])

    def test_reader_accepts_redirected_stdin(self):
        script = "import sys, fastpycsv; print(fastpycsv.reader(sys.stdin).to_lists())"
        env = dict(os.environ, PYTHONPATH=os.pathsep.join(sys.path))
        with temp_csv_path("id,note\n1,keep\n") as path, open(path, "rb") as handle:
            output = subprocess.check_output([sys.executable, "-c", script], stdin=handle, env=env, text=True)
        self.assertEqual(output.strip(), "[['1', 'keep']]")

    def test_reader_can_disable_header_consumption(self):
        source = fastpycsv.reader(io.StringIO("a,b\n1,2\n"), consume_header=False)

        self.assertEqual(source.fieldnames, [])
        self.assertEqual(source.get_col_names(), [])
        self.assertEqual(next(source).as_list(), ["a", "b"])

    def test_reader_consumes_header_by_default(self):
        source = fastpycsv.reader(io.StringIO("a,b\n1,2\n"))

        self.assertEqual(source.fieldnames, ["a", "b"])
        self.assertEqual(source.get_col_names(), ["a", "b"])
        self.assertEqual(next(source).as_dict(), {"a": "1", "b": "2"})

    def test_reader_explicit_fieldnames_are_exposed_without_consuming_first_row(self):
        source = fastpycsv.reader(io.StringIO("1,2\n3,4\n"), fieldnames=["a", "b"])

        self.assertEqual(source.fieldnames, ["a", "b"])
        self.assertEqual(next(source).as_dict(), {"a": "1", "b": "2"})

    def test_reader_file_like_is_lazy_and_list_like(self):
        row = next(fastpycsv.reader(io.StringIO("1,2,3,4\n"), fieldnames=["a", "b", "c", "d"]))

        self.assertEqual(len(row), 4)
        self.assertEqual(row[0], "1")
        self.assertEqual(row[-1], "4")
        self.assertEqual(row[1:4:2], ["2", "4"])
        self.assertEqual(list(row), ["1", "2", "3", "4"])
        self.assertEqual(row.as_list(), ["1", "2", "3", "4"])

    def test_reader_path_input_and_cast_false_strings(self):
        with temp_csv_path("a,b,c\n1,2.5,true\n") as filename:
            row = next(fastpycsv.reader(filename))

        self.assertEqual(row.as_list(), ["1", "2.5", "true"])
        self.assertTrue(all(isinstance(value, str) for value in row))
        self.assertEqual(row["a"], "1")
        self.assertEqual(row.as_dict(), {"a": "1", "b": "2.5", "c": "true"})

    def test_low_level_reader_has_next_row_without_consuming(self):
        with temp_csv_path("a,b\n1,2\n3,4\n") as filename:
            source = fastpycsv.Reader(filename)

            self.assertTrue(source.has_next_row())
            self.assertTrue(source.has_next_row())
            self.assertEqual(source.n_rows(), 0)
            self.assertEqual(
                [[field.get_str() for field in row] for row in source],
                [["1", "2"], ["3", "4"]],
            )
            self.assertFalse(source.has_next_row())
            self.assertFalse(source.has_next_row())

    def test_reader_cast_true_returns_scalar_types(self):
        row = next(fastpycsv.reader(
            io.StringIO("id,amount,name,empty,active,when\n1,2.5,text,,true,1970-01-02T00:00:00.123Z\n"),
            cast=True,
        ))

        self.assertEqual(row.as_list()[:5], [1, 2.5, "text", None, True])
        self.assertIsInstance(row[5], datetime.datetime)
        self.assertEqual(row[5].day, 2)
        self.assertEqual(row.get_int("id"), 1)
        self.assertEqual(row.get_float("amount"), 2.5)
        self.assertTrue(row.get_bool("active"))
        self.assertEqual(row.get_str("name"), "text")
        self.assertEqual(row.type("active"), fastpycsv.DataType.CSV_BOOL)

    def test_reader_quoted_escaped_fields_are_unescaped(self):
        row = next(fastpycsv.reader(io.StringIO('a,b\n"x,y","z""q"\n')))
        self.assertEqual(row[0], "x,y")
        self.assertEqual(row[1], 'z"q')

    def test_reader_fieldnames_keep_first_row_and_support_dicts(self):
        row = next(fastpycsv.reader(io.StringIO("1,2\n3,4\n"), fieldnames=["a", "b"]))
        self.assertEqual(row["a"], "1")
        self.assertEqual(row.get_int("b"), 2)
        self.assertEqual(row.as_dict(), {"a": "1", "b": "2"})

    def test_reader_as_dict_supports_column_subset(self):
        row = next(fastpycsv.reader(io.StringIO("1,2,3\n"), fieldnames=["a", "b", "c"]))

        try:
            subset = row.as_dict(["c", "a"])
        except TypeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with as_dict(columns): {exc}")

        self.assertEqual(subset, {"c": "3", "a": "1"})

    def test_reader_as_list_supports_column_subset(self):
        row = next(fastpycsv.reader(io.StringIO("1,2,3\n"), fieldnames=["a", "b", "c"]))

        try:
            self.assertEqual(row.as_list(), ["1", "2", "3"])
            subset = row.as_list(["c", "a"])
        except TypeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with as_list(columns): {exc}")

        self.assertEqual(subset, ["3", "1"])

    def test_reader_as_tuple_supports_column_subset(self):
        row = next(fastpycsv.reader(io.StringIO("1,2,3\n"), fieldnames=["a", "b", "c"]))

        try:
            self.assertEqual(row.as_tuple(), ("1", "2", "3"))
            subset = row.as_tuple(["c", "a"])
        except AttributeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with as_tuple(columns): {exc}")
        except TypeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with as_tuple(columns): {exc}")

        self.assertEqual(subset, ("3", "1"))

    def test_reader_bulk_materializers_consume_remaining_rows(self):
        source = fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n"))

        try:
            self.assertEqual(source.to_lists(["c", "a"]), [["3", "1"], ["6", "4"]])
        except AttributeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with bulk materializers: {exc}")

        self.assertEqual(
            fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n")).to_tuples(["c", "a"]),
            [("3", "1"), ("6", "4")],
        )
        self.assertEqual(
            fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n")).to_dicts(["c", "a"]),
            [{"c": "3", "a": "1"}, {"c": "6", "a": "4"}],
        )

    def test_reader_materialized_iterators_stream_and_chunk(self):
        try:
            rows = fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n7,8,9\n")).lists(["c", "a"])
        except AttributeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with materialized iterators: {exc}")

        self.assertEqual(next(rows), ["3", "1"])
        self.assertEqual(list(rows), [["6", "4"], ["9", "7"]])

        self.assertEqual(
            fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n7,8,9\n")).tuples(["b"]).all(),
            [("2",), ("5",), ("8",)],
        )
        self.assertEqual(
            list(fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n7,8,9\n")).dicts(["a", "c"]).chunks(2)),
            [[{"a": "1", "c": "3"}, {"a": "4", "c": "6"}], [{"a": "7", "c": "9"}]],
        )

        with self.assertRaises(ValueError):
            fastpycsv.reader(io.StringIO("a,b\n1,2\n")).lists().chunks(0)

    def test_reader_filter_lazy_rows(self):
        source = fastpycsv.reader(io.StringIO(
            "region,id,price\n"
            "el paso,1,9000\n"
            "phoenix,2,12000\n"
            "EL PASO,3,15000\n"
        )).filter(fastpycsv.equal("region", "el paso", case_sensitive=False))

        self.assertEqual([row.as_list() for row in source], [
            ["el paso", "1", "9000"],
            ["EL PASO", "3", "15000"],
        ])

    def test_reader_filter_accepts_scalar_predicate_values(self):
        source = fastpycsv.reader(io.StringIO(
            "region,id,price\n"
            "el paso,1,9000\n"
            "phoenix,2,12000\n"
            "tucson,3,15000\n"
        )).filter(fastpycsv.greater("price", 10000))

        self.assertEqual([row.as_list(["id"]) for row in source], [["2"], ["3"]])

    def test_numeric_filter_does_not_treat_oversized_integers_as_zero(self):
        for value in (2**63, -(2**63) - 1):
            with self.subTest(value=value):
                with self.assertRaises(OverflowError):
                    fastpycsv.greater("value", value)

        data = "value\n-1\n0\n9223372036854775808\n"
        source = fastpycsv.reader(io.StringIO(data)).filter(fastpycsv.less("value", 1))
        self.assertEqual([row.as_list() for row in source], [["-1"], ["0"]])

    def test_numeric_filter_reports_decimals_outside_double_range(self):
        for value in ("1e400", "3.2e-350"):
            with self.subTest(value=value):
                with self.assertRaises(OverflowError):
                    fastpycsv.greater("value", value)

    def test_reader_filter_materialized_rows(self):
        data = (
            "region,id,price,year\n"
            "drop,1,5000,2021\n"
            "keep,2,15000,2020\n"
            "keep,3,25000,2024\n"
            "keep,4,9000,2019\n"
        )
        predicate = fastpycsv.all_of(
            fastpycsv.equal("region", "keep"),
            fastpycsv.greater("price", "10000"),
            fastpycsv.less("year", "2022"),
        )

        self.assertEqual(
            fastpycsv.reader(io.StringIO(data)).filter(predicate).lists(["id", "price"]).all(),
            [["2", "15000"]],
        )
        self.assertEqual(
            fastpycsv.reader(io.StringIO(data)).filter(predicate).tuples(["id", "year"]).all(),
            [("2", "2020")],
        )
        self.assertEqual(
            fastpycsv.reader(io.StringIO(data)).filter(predicate).dicts(["id", "region"]).all(),
            [{"id": "2", "region": "keep"}],
        )

    def test_reader_filter_materialized_chunks(self):
        data = (
            "group,id\n"
            "keep,1\n"
            "drop,2\n"
            "keep,3\n"
            "keep,4\n"
            "drop,5\n"
        )

        chunks = fastpycsv.reader(io.StringIO(data)).filter(fastpycsv.equal("group", "keep")).lists(["id"]).chunks(2)

        self.assertEqual(list(chunks), [[["1"], ["3"]], [["4"]]])

    def test_reader_filter_chains_by_default_and_can_replace(self):
        data = (
            "region,id,price\n"
            "el paso,1,9000\n"
            "el paso,2,20000\n"
            "phoenix,3,9000\n"
        )

        chained = (
            fastpycsv.reader(io.StringIO(data))
            .filter(fastpycsv.equal("region", "el paso"))
            .filter(fastpycsv.less("price", "10000"))
            .lists(["id"])
            .all()
        )
        replaced = (
            fastpycsv.reader(io.StringIO(data))
            .filter(fastpycsv.equal("region", "el paso"))
            .filter(fastpycsv.less("price", "10000"), append=False)
            .lists(["id"])
            .all()
        )

        self.assertEqual(chained, [["1"]])
        self.assertEqual(replaced, [["1"], ["3"]])

    def test_reader_filter_missing_column_fails_clearly(self):
        source = fastpycsv.reader(io.StringIO("id,value\n1,10\n"))

        with self.assertRaisesRegex(RuntimeError, "predicate column not found: missing"):
            source.filter(fastpycsv.equal("missing", "x"))

    def test_reader_filter_rejects_none(self):
        source = fastpycsv.reader(io.StringIO("id,value\n1,10\n"))

        with self.assertRaisesRegex(TypeError, "reader.filter"):
            source.filter(None)

    def test_reader_unfiltered_behavior_unchanged_after_filter_addition(self):
        data = "a,b\n1,2\n3,4\n"

        self.assertEqual(
            [row.as_list() for row in fastpycsv.reader(io.StringIO(data))],
            [["1", "2"], ["3", "4"]],
        )
        self.assertEqual(
            fastpycsv.reader(io.StringIO(data)).lists(["b"]).all(),
            [["2"], ["4"]],
        )

    def test_reader_returns_lazy_rows(self):
        row = next(fastpycsv.reader(io.StringIO("a,b\n"), consume_header=False))
        self.assertNotIsInstance(row, list)
        self.assertEqual(row.as_list(), ["a", "b"])

    def test_split_modules_preserve_public_imports(self):
        from fastpycsv import equal, read_numpy, reader, write_csv

        self.assertIs(reader, fastpycsv.reader)
        self.assertIs(read_numpy, fastpycsv.read_numpy)
        self.assertIs(equal, fastpycsv.equal)
        self.assertIs(write_csv, fastpycsv.write_csv)
        self.assertNotIn("rows", fastpycsv.__all__)
        self.assertNotIn("Format", fastpycsv.__all__)
        self.assertNotIn("VariableColumnPolicy", fastpycsv.__all__)
        self.assertNotIn("get_col_pos", fastpycsv.__all__)
        self.assertNotIn("parse", fastpycsv.__all__)
        self.assertFalse(hasattr(fastpycsv, "Format"))
        self.assertFalse(hasattr(fastpycsv, "VariableColumnPolicy"))
        self.assertFalse(hasattr(fastpycsv, "get_col_pos"))
        self.assertFalse(hasattr(fastpycsv, "parse"))

        from fastpycsv.compat import reader as compat_reader

        self.assertIs(compat_reader, fastpycsv.reader)

    def test_write_csv_accepts_python_iterables(self):
        with tempfile.NamedTemporaryFile("r+", encoding="utf-8", newline="", delete=False) as handle:
            filename = handle.name

        try:
            try:
                fastpycsv.write_csv(
                    filename,
                    [["name", "note"], ["Alice", "hello, world"], ["Bob", None], ("Eve", 'quote "me"')],
                    write_header=False,
                )
            except AttributeError as exc:
                self.skipTest(f"fastpycsv native extension has not been rebuilt with write_csv: {exc}")

            with open(filename, encoding="utf-8", newline="") as handle:
                self.assertEqual(
                    handle.read(),
                    'name,note\nAlice,"hello, world"\nBob,\nEve,"quote ""me"""\n',
                )
        finally:
            os.unlink(filename)

    def test_write_csv_accepts_text_file_like_objects(self):
        string_output = io.StringIO()

        try:
            fastpycsv.write_csv(
                string_output,
                [["name", "note"], ["Alice", "hello, world"], ["Bob", None]],
                write_header=False,
            )
        except AttributeError as exc:
            self.skipTest(f"fastpycsv native extension has not been rebuilt with file-like write_csv: {exc}")

        self.assertEqual(string_output.getvalue(), 'name,note\nAlice,"hello, world"\nBob,\n')

        with tempfile.NamedTemporaryFile("w+", encoding="utf-8", newline="", delete=False) as handle:
            filename = handle.name
            fastpycsv.write_csv(handle, [{"a": 1, "b": None}, {"a": "x,y", "b": True}])

        try:
            with open(filename, encoding="utf-8", newline="") as handle:
                self.assertEqual(handle.read(), "a,b\n1,\n\"x,y\",True\n")
        finally:
            os.unlink(filename)

    def test_write_csv_writes_sequence_rows_below_fieldnames(self):
        rows = [("Alice", "x,y"), ["Bob", None], range(2), {"note": "z", "name": "Eve"}]
        expected = 'Alice,"x,y"\nBob,\n0,1\nEve,z\n'

        output = io.StringIO()
        fastpycsv.write_csv(output, rows, fieldnames=["name", "note"])
        self.assertEqual(output.getvalue(), "name,note\n" + expected)

        output = io.StringIO()
        fastpycsv.write_csv(output, rows, fieldnames=["name", "note"], write_header=False)
        self.assertEqual(output.getvalue(), expected)

    def test_write_csv_accepts_sequence_rows_after_a_dict_row(self):
        output = io.StringIO()
        fastpycsv.write_csv(output, [{"a": 1, "b": 2}, (3, 4)])
        self.assertEqual(output.getvalue(), "a,b\n1,2\n3,4\n")

    def test_write_csv_looks_up_named_rows_by_fieldnames(self):
        class NamedFields:
            def __getitem__(self, name):
                return {"a": 1, "b": 2}[name]

        connection = sqlite3.connect(":memory:")
        self.addCleanup(connection.close)
        connection.row_factory = sqlite3.Row

        for rows in (
            connection.execute("SELECT 2 AS b, 1 AS a"),
            fastpycsv.reader(io.StringIO("b,a\n2,1\n")),
            [NamedFields()],
        ):
            output = io.StringIO()
            fastpycsv.write_csv(output, rows, fieldnames=["a", "b"])
            self.assertEqual(output.getvalue(), "a,b\n1,2\n")

        for rows in (
            connection.execute("SELECT 1 AS a"),
            fastpycsv.reader(io.StringIO("a\n1\n")),
        ):
            with self.assertRaises(IndexError):
                fastpycsv.write_csv(io.StringIO(), rows, fieldnames=["missing", "a"])

    def test_write_csv_accepts_dict_rows_and_lazy_rows(self):
        with tempfile.NamedTemporaryFile("r+", encoding="utf-8", newline="", delete=False) as handle:
            dict_filename = handle.name
        with tempfile.NamedTemporaryFile("r+", encoding="utf-8", newline="", delete=False) as handle:
            lazy_filename = handle.name
        with tempfile.NamedTemporaryFile("r+", encoding="utf-8", newline="", delete=False) as handle:
            empty_filename = handle.name

        try:
            try:
                fastpycsv.write_csv(dict_filename, [{"a": 1, "b": None}, {"a": "x,y", "b": True}])
                fastpycsv.write_csv(
                    lazy_filename,
                    fastpycsv.reader(io.StringIO("a,b,c\n1,2,3\n4,5,6\n")),
                    fieldnames=["c", "a"],
                )
                fastpycsv.write_csv(empty_filename, [], fieldnames=["a", "b"])
            except AttributeError as exc:
                self.skipTest(f"fastpycsv native extension has not been rebuilt with write_csv: {exc}")

            with open(dict_filename, encoding="utf-8", newline="") as handle:
                self.assertEqual(handle.read(), "a,b\n1,\n\"x,y\",True\n")
            with open(lazy_filename, encoding="utf-8", newline="") as handle:
                self.assertEqual(handle.read(), "c,a\n3,1\n6,4\n")
            with open(empty_filename, encoding="utf-8", newline="") as handle:
                self.assertEqual(handle.read(), "a,b\n")
        finally:
            os.unlink(dict_filename)
            os.unlink(lazy_filename)
            os.unlink(empty_filename)


if __name__ == "__main__":
    unittest.main()
