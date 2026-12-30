# Serveur de duels

`duel.py` gère les comptes, les salons et les combats rapides. Les parties en réseau local fonctionnent sans serveur.

## Hébergement

Le serveur utilise Python 3 et un certificat TLS. Ouvrir les ports 39762/TCP pour les salons et 39763/UDP pour le relais.

À la racine du dépôt, indiquer les chemins du certificat et de sa clé privée au format PEM.

```sh
export ITACHI_CERT=/etc/itachi/cert.pem
export ITACHI_KEY=/etc/itachi/key.pem
openssl x509 -in "$ITACHI_CERT" -outform DER | openssl dgst -sha256 -r | cut -d " " -f 1
python3 Server/duel.py
```

La troisième commande affiche l’empreinte du certificat à transmettre aux joueurs. Les comptes sont enregistrés dans `accounts.sqlite` par défaut. La variable `ITACHI_DB` permet de choisir un autre fichier.

## Connexion

Sur chaque Mac, remplacer l’adresse d’exemple par l’IPv4 du serveur et renseigner les 64 caractères de l’empreinte, sans espaces ni tirets.

```sh
export ITACHI_SERVER_IP=192.0.2.1
export ITACHI_CERT_SHA256='<empreinte>'
build/native/Melvine.app/Contents/MacOS/Melvine
```

Pour un duel entre amis, choisir **Jouer en ligne → Créer un salon**. Sur l’autre Mac, saisir le code à dix caractères dans **Rejoindre un salon**.
