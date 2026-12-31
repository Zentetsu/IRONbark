"""
File: test_module.py
Created Date: Wednesday, July 3rd 2020, 9:08:42 pm
Author: Zentetsu

----

Last Modified: Tue Nov 05 2024
Modified By: Zentetsu

----

Project: IRONbark
Copyright (c) 2020 Zentetsu

----

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

----

HISTORY:
2020-10-14	Zen	Updating test
2020-10-13	Zen	Updating test
2020-07-23	Zen	Adding test for JSON file
2020-07-08	Zen	Creating file
2023-10-18  Zen Updating test
2024-10-30	Zen	Fuxning test and error output
2024-11-04	Zen	Updating docstring + unittest
2024-11-05	Zen	Avoid infinite loop when FAIL
"""  # noqa

import os
import sys

TESTS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(TESTS))

from IRONbark.Module import Module  # noqa: E402
import unittest  # noqa: E402


def _file(name: str) -> str:
    """Give the path of a JSON file of the tests folder, wherever the tests are run from."""
    return os.path.join(TESTS, name)



class TestIRONBark(unittest.TestCase):
    """Test IRONBark module."""

    def test_creation(self) -> None:
        """Test Module creation."""
        try:
            m = Module("test__0", silent=True)
            self.assertTrue(m.getLSName() == ([], []))
        except:
            self.assertTrue(False)

    def test_addSender(self) -> None:
        """Test adding a Sender to a Module."""
        try:
            m = Module("test_1", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            self.assertTrue(m.getValue("sender_1")["tick"] == 0)
            self.assertTrue(m["sender_1"]["tick"] == 0)
            self.assertTrue(m["sender_1"]["state"] == "idle")
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_addListener(self) -> None:
        """Test adding a Listener to a Module without Sender."""
        try:
            m = Module("test_2", silent=True)
            m.addListener("sender_1")
            self.assertTrue(m["sender_1"] is None)
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_addListener_2(self) -> None:
        """Test adding a Listener to a Module with Sender."""
        try:
            m = Module("test_3", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2 = Module("test_3b", silent=True)
            m2.addListener("sender_1")
            self.assertTrue(m2.getValue("sender_1")["tick"] == 0)
            self.assertTrue(m2["sender_1"]["tick"] == 0)
            self.assertTrue(m2["sender_1"]["state"] == "idle")
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_restart(self) -> None:
        """Test restarting a Module."""
        try:
            m = Module("test_4", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m.restartModule("sender_1")
            m.stopModule()
            self.assertTrue(True)
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_stopStart(self) -> None:
        """Test stopping and starting a Module."""
        try:
            m = Module("test_5", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m.stopModule("sender_1")
            m.startModule("sender_1")
            m.stopModule()
            self.assertTrue(True)
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_setValue(self) -> None:
        """Test setting a value to a Sender."""
        try:
            m = Module("test_7", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m["sender_1"]["tick"] = 20
            self.assertTrue(m.getValue("sender_1")["tick"] == 20)
            self.assertTrue(m["sender_1"]["tick"] == 20)
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_setValue_2(self) -> None:
        """Test setting a value to a Sender from another Module."""
        try:
            m = Module("test_8a", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2 = Module("test_8b", silent=True)
            m2.addListener("sender_1")
            m["sender_1"]["tick"] = 20
            self.assertTrue(m2.getValue("sender_1")["tick"] == 20)
            self.assertTrue(m2["sender_1"]["tick"] == 20)
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_setValue_3(self) -> None:
        """Test setting a value to a Sender from another Module."""
        try:
            m = Module("test_9a", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2 = Module("test_9b", silent=True)
            m2.addListener("sender_1")
            m2["sender_1"]["tick"] = 20
            self.assertTrue(m.getValue("sender_1")["tick"] == 20)
            self.assertTrue(m2["sender_1"]["tick"] == 20)
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_delSender(self) -> None:
        """Test removing a Sender from a Module."""
        try:
            m = Module("test_10", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            _s, _ = m.getLSName()
            self.assertTrue(len(_s) == 1)
            m.delSender("sender_1")
            _s, _ = m.getLSName()
            self.assertTrue(len(_s) == 0)
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_delListener(self) -> None:
        """Test removing a Listener from a Module."""
        try:
            m = Module("test_11a", silent=True)
            m2 = Module("test_11b", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2.addListener("sender_1")
            _, _l = m2.getLSName()
            self.assertTrue(len(_l) == 1)
            m2.delListener("sender_1")
            _, _l = m2.getLSName()
            self.assertTrue(len(_l) == 0)
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_(self) -> None:
        """Test stopping a Module."""
        try:
            m = Module("test_12a", silent=True)
            m2 = Module("test_12b", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2.addListener("sender_1")
            m.stopModule("sender_1")
            m.stopModule()
            m2.stopModule()
            self.assertTrue(True)
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_availability(self) -> None:
        """Test availability of a Module."""
        try:
            m = Module("test_13", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            self.assertTrue(m.getLSAvailability(sender=True) == ([True], []))
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_availability_2(self) -> None:
        """Test availability of a Module bis."""
        try:
            m = Module("test_14a", silent=True)
            m2 = Module("test_14b", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2.addListener(name="sender_1")
            self.assertTrue(m.getLSAvailability(sender=True) == ([True], []))
            self.assertTrue(m2.getLSAvailability(listener=True) == ([], [True]))
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_JSON(self) -> None:
        """Test creating a Module from a JSON file."""
        try:
            m = Module(file=_file("test.json"), silent=True)
            self.assertTrue(m.getValue("sender_1") == {"tick": 0})
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_JSON_2(self) -> None:
        """Test creating a Module from a JSON file bis."""
        try:
            m = Module(file=_file("test.json"), silent=True)
            m2 = Module(file=_file("test2.json"), silent=True)
            self.assertTrue(m2.getValue("sender_1") == {"tick": 0})
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_communication_server(self) -> None:
        """Test communication server side."""
        try:
            m = Module(file=_file("test3_S.json"), silent=True)
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_communication_client(self) -> None:
        """Test communication client side."""
        try:
            m = Module(file=_file("test3_L.json"), silent=True)
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_communication(self) -> None:
        """Test communication between server and client."""
        try:
            m1 = Module(file=_file("test3_S.json"), silent=True)
            m2 = Module(file=_file("test3_L.json"), silent=True)
            self.assertTrue(m1["sender_1"]["tick"] == m2["sender_1"]["tick"])
            m1["sender_1"]["tick"] = 10
            self.assertTrue(m1["sender_1"]["tick"] == m2["sender_1"]["tick"])
            m2.stopModule()
            m1.stopModule()
        except:
            m2.stopModule()
            m1.stopModule()
            self.assertTrue(False)

    def test_communication_advanced(self) -> None:
        """Test communication between server and client advanced."""
        try:
            import time

            m1 = Module(file=_file("test3_S.json"), silent=True)
            m2 = Module(file=_file("test3_L.json"), silent=True)
            self.assertTrue(m1["sender_1"]["tick"] == m2["sender_1"]["tick"])
            m1.stopModule()
            self.assertTrue(m2.getValue("sender_1") is None)
            time.sleep(0.5)
            m1.restartModule("sender_1")
            time.sleep(0.5)
            self.assertTrue(m1["sender_1"]["tick"] == m2.getValue("sender_1")["tick"])
            m1.stopModule()
            m2.stopModule()
        except:
            m1.stopModule()
            m2.stopModule()
            self.assertTrue(False)


    def test_listener_finds_a_later_sender(self) -> None:
        """Test a Listener added before its Sender, and after the Sender stopped and started again."""
        try:
            m2 = Module("test_15b", silent=True)
            m2.addListener("sender_1")
            self.assertTrue(m2["sender_1"] is None)
            self.assertTrue(m2.getValue("sender_1") is None)
            self.assertTrue(m2.getLSAvailability(listener=True) == ([], [False]))
            m = Module("test_15a", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            self.assertTrue(m2["sender_1"]["tick"] == 0)
            m["sender_1"]["tick"] = 5
            self.assertTrue(m2.getValue("sender_1") == {"tick": 5, "state": "idle"})
            m.stopModule()
            self.assertTrue(m["sender_1"] is None)
            self.assertTrue(m.getValue("sender_1") is None)
            self.assertTrue(m.getLSAvailability(sender=True) == ([False], []))
            self.assertTrue(m2["sender_1"] is None)
            self.assertTrue(m2.getValue("sender_1") is None)
            m.startModule()
            self.assertTrue(m.getLSAvailability(sender=True) == ([True], []))
            self.assertTrue(m2["sender_1"]["tick"] == 0)
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_setValue_4(self) -> None:
        """Test setValue with several fields, from a Sender and from a Listener."""
        try:
            m = Module("test_16a", silent=True)
            m.addSender(name="sender_1", path=_file("test_sender.json"))
            m2 = Module("test_16b", silent=True)
            m2.addListener("sender_1")
            m.setValue("sender_1", {"tick": 3, "state": "moving"})
            self.assertTrue(m2.getValue("sender_1") == {"tick": 3, "state": "moving"})
            m2.setValue("sender_1", {"tick": 4})
            self.assertTrue(m.getValue("sender_1") == {"tick": 4, "state": "moving"})
            m.restartModule()
            self.assertTrue(m2.getValue("sender_1") == {"tick": 0, "state": "idle"})
            m.stopModule()
            m2.stopModule()
        except:
            m.stopModule()
            m2.stopModule()
            self.assertTrue(False)

    def test_addSender_value(self) -> None:
        """Test adding a Sender from a dict, without name or version, and with a wrong name."""
        from IRONbark.IRONError import IRONMultiInputError, IRONNameMismatch

        try:
            m = Module("test_17", silent=True)
            fields = [{"name": "tick", "type": "int", "default": 7}]
            m.addSender(name="sender_1", value={"fields": fields})
            self.assertTrue(m["sender_1"]["tick"] == 7)
            with self.assertRaises(IRONNameMismatch):
                m.addSender(name="sender_2", value={"name": "other", "fields": fields})
            with self.assertRaises(IRONMultiInputError):
                m.addSender(name="sender_2")
            self.assertTrue(m.getLSName() == (["sender_1"], []))
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

    def test_dumpJSON(self) -> None:
        """Test saving a Module to a JSON file and creating a Module from it."""
        import os
        import tempfile

        try:
            m = Module(file=_file("test.json"), silent=True)
            m.addListener("nobody")
            path = os.path.join(tempfile.mkdtemp(), "dump.json")
            m.dumpJSON(path)
            m.stopModule()
            m = Module(file=path, silent=True)
            self.assertTrue(m.getLSName() == (["sender_1"], ["nobody"]))
            self.assertTrue(m.getValue("sender_1") == {"tick": 0})
            m.stopModule()
        except:
            m.stopModule()
            self.assertTrue(False)

if __name__ == "__main__":
    suite = unittest.TestLoader().loadTestsFromTestCase(TestIRONBark)
    testResult = unittest.TextTestRunner(verbosity=2).run(suite)
