"""The Bluetooth LE side on a Raspberry Pi (BlueZ, through the bless library)."""

import logging

from bless import BlessServer, GATTAttributePermissions, GATTCharacteristicProperties

log = logging.getLogger("inkyframe.ble")

SERVICE = "8f2c29d1-af8b-4b48-baca-0ac479dfc34a"
RX = "8f2c0001-af8b-4b48-baca-0ac479dfc34a"
TX = "8f2c0002-af8b-4b48-baca-0ac479dfc34a"
DATA = "8f2c0003-af8b-4b48-baca-0ac479dfc34a"


class Radio:
    def __init__(self, loop, name):
        """name: what the frame advertises as, its own name (Store.own_name), not the one it was given in the app."""
        self.loop = loop
        self.name = name
        self.service = None  # set by main
        self.server = BlessServer(name=name, loop=loop)
        self.server.write_request_func = self._written
        self.server.read_request_func = lambda characteristic, **_: characteristic.value

    async def start(self):
        await self.server.add_new_service(SERVICE)
        write, plain = GATTAttributePermissions.writeable, GATTAttributePermissions.readable
        await self.server.add_new_characteristic(SERVICE, RX, GATTCharacteristicProperties.write, None, write)
        await self.server.add_new_characteristic(SERVICE, TX, GATTCharacteristicProperties.notify, None, plain)
        await self.server.add_new_characteristic(
            SERVICE, DATA, GATTCharacteristicProperties.write_without_response, None, write)
        await self.server.start()
        log.info("advertising as %s", self.name)

    def send(self, fragment):
        """One fragment to the phone, as a notification on TX."""
        self.server.get_characteristic(TX).value = bytearray(fragment)
        self.server.update_value(SERVICE, TX)

    def _written(self, characteristic, value, **_):
        uuid = str(characteristic.uuid).lower()
        try:
            if uuid == DATA:
                self.service.on_data(bytes(value))
            elif uuid == RX:
                self.service.on_rx(bytes(value))
        except Exception:
            log.exception("could not handle a write")
