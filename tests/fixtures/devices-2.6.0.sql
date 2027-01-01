-- What version 2.6.0 has stored of two emulated keys
CREATE TABLE devices (device_id TEXT PRIMARY KEY, device_name TEXT NOT NULL, requires_password INTEGER NOT NULL DEFAULT 0, last_seen TEXT, created_at TEXT NOT NULL, firmware_version TEXT, device_model INTEGER, serial_number INTEGER, form_factor INTEGER);
INSERT INTO devices VALUES('fedcba0987654321','My key',0,'2027-01-01T23:37:14','2027-01-01T23:36:49','5.4.3',16779775,0,0);
INSERT INTO devices VALUES('1234567890abcdef','YubiKey 5 NFC',1,'2027-01-01T23:37:14','2027-01-01T23:37:14','5.4.3',16779775,0,0);
CREATE TABLE credentials (id INTEGER PRIMARY KEY AUTOINCREMENT, device_id TEXT NOT NULL, credential_name TEXT NOT NULL, issuer TEXT, account TEXT, period INTEGER DEFAULT 30, algorithm INTEGER DEFAULT 1, digits INTEGER DEFAULT 6, type INTEGER DEFAULT 2, requires_touch INTEGER DEFAULT 0, FOREIGN KEY (device_id) REFERENCES devices(device_id) ON DELETE CASCADE, UNIQUE(device_id, credential_name));
INSERT INTO credentials VALUES(2,'fedcba0987654321','GitHub:user','GitHub','user',30,1,6,2,0);
INSERT INTO credentials VALUES(3,'fedcba0987654321','60/Bank:user','Bank','user',60,1,6,2,1);
INSERT INTO credentials VALUES(4,'fedcba0987654321','counter',NULL,'counter',0,1,6,1,0);
