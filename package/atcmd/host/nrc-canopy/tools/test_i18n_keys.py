"""The UI's string files against the keys the UI uses (tools/check_i18n.py): every key static/index.html
(data-i18n, -title, -placeholder, -aria, -tip) or static/js/*.js (t('x.y'), tOr, a key in a table) uses is in
en.json and ko.json, the two have the same keys, and no key is left that nothing uses. Keys built from a prefix
(t('send.st.' + status), 'iface.short.' + adapter, ...) count through check_i18n.DYNAMIC, the allow-list of prefixes
with the values they take and where each is built; a prefix the JS no longer builds fails too.

    python3 -m unittest discover tools
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_i18n  # noqa: E402


class I18nKeysTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.r = check_i18n.check()

    def test_used_keys_exist(self):
        self.assertEqual(self.r["missing"]["en"], [], "keys the UI uses missing from en.json")
        self.assertEqual(self.r["missing"]["ko"], [], "keys the UI uses missing from ko.json")

    def test_same_keys(self):
        self.assertEqual(self.r["ko_only"], [], "keys only in ko.json")
        self.assertEqual(self.r["en_only"], [], "keys only in en.json")

    def test_no_unused_key(self):
        self.assertEqual(self.r["unused"], [], "keys nothing uses (not in index.html, static/js or DYNAMIC)")

    def test_dynamic_prefixes_built(self):
        self.assertEqual(self.r["unbuilt"], [], "DYNAMIC prefixes no static/js file builds a key from")

    def test_catches_unused_key(self):
        """The check itself: a key nothing uses, in both files, is reported (and a value of a DYNAMIC family that the
        list does not name is one too)."""
        load = check_i18n.load

        def load_more(lang):
            d = load(lang)
            d["node.no_such_key"] = "x"
            d["send.st.no_such_status"] = "x"
            return d
        check_i18n.load = load_more
        try:
            r = check_i18n.check()
        finally:
            check_i18n.load = load
        self.assertIn("node.no_such_key", r["unused"])
        self.assertIn("send.st.no_such_status", r["unused"])

    def test_catches_unbuilt_prefix(self):
        self.assertEqual(check_i18n.unbuilt_prefixes({"x.js": "t('send.st.' + s); t(`tour.${k}.title`)"}),
                         [p for p in check_i18n.DYNAMIC if p not in ("send.st.", "tour.@.title", "tour.@.body")])


if __name__ == "__main__":
    unittest.main()
