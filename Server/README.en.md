# Duel server

[Français](README.md)

Local matches work without a server. For internet matches, the host needs Python 3, a TLS certificate and its private key in PEM format. Allow TCP port 39762 for rooms and UDP port 39763 for the relay.

## Host

From the repository root, set the paths to the certificate and key. Share the SHA-256 fingerprint printed by OpenSSL with the players.

```sh
export ITACHI_CERT=/etc/itachi/cert.pem
export ITACHI_KEY=/etc/itachi/key.pem
openssl x509 -in "$ITACHI_CERT" -outform DER | openssl dgst -sha256 -r | cut -d " " -f 1
python3 Server/duel.py
```

Accounts are stored in `accounts.sqlite` by default. Set `ITACHI_DB` to change the path.

## Players

On both Macs, fill in the server's IPv4 address and the 64 lowercase hex digits of the fingerprint. Launch the game from the same terminal.

```sh
export ITACHI_SERVER_IP=192.0.2.1
export ITACHI_CERT_SHA256='<fingerprint>'
build/native/Melvine.app/Contents/MacOS/Melvine
```

Choose **Jouer en ligne → Créer un salon** and share the ten-character code. The other player enters it under **Rejoindre un salon**.
