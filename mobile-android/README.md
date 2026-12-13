# WiiTunarr Announcer (Android)

Install the signed APK from the v1.6.0 release. Requires Android 8 or newer.
Enter your own PC bridge address from its Mobile tab. The public app has no
preconfigured server address. Connect on your home LAN, or use your own Tailscale
network. No pairing code is required for private-network connections.

Supports text bulletins, a bordered image panel, image-only broadcasts, quiet
or custom sounds, volume/repeat, private visual preview and Restore programming.
The PC bridge must stay running. Preview never broadcasts.

Build with JDK17, Gradle8.13, SDK35 and AGP8.13.2. Release signing is read from
%LOCALAPPDATA%/WiiTunarr/AndroidSigning/signing.properties; supply your own keystore.
No private signing files are tracked or distributed. The app only contacts the
bridge address entered by the user; it has no developer-server endpoint.
