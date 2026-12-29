# Grenville playtest on the Pi

Share [the homepage](https://fieldwork.mynetgear.com/) and give players the password separately. Anyone with the shared password can download the build.

Caddy terminates HTTPS and sends the sign-in form and sign-out requests to a Python service over `/run/grenville-auth/auth.sock`. The service checks the submitted password against an Argon2id hash supplied by systemd. It limits password submissions to five per minute per IP and sixty per minute overall.

After sign-in, the service sends a Secure, HttpOnly session cookie and redirects to `/download/`. Caddy checks the session before serving the page or ZIP, including the original share links. Sessions expire after 12 hours. Signing out removes the current session. Restarting the login service clears all sessions.

## Home network and internet access

The NETGEAR RAX20 reserves `192.168.1.35` for the Pi. Its manual **GrenvilleWeb** rule forwards TCP port 443 to the same port on that address. This lets home devices reach the Pi through the public hostname using NAT loopback. The old `grenville-forward.timer` on the Pi is disabled.

The rule persists when Caddy stops. A different service listening on the Pi’s LAN address on TCP 443 would also receive internet traffic. Remove the rule before reassigning that address or port.

To stop forwarding, open the router’s **Advanced → Advanced Setup → Port Forwarding / Port Triggering** page, select **GrenvilleWeb** and choose **Delete Service**. This also stops HTTPS certificate renewal through that port. Leave the separate **Fieldwork** game rule alone.

## Change the password

Run this from the workstation. Both prompts hide the password. Restarting the service loads the new hash and signs everyone out.

```sh
ssh -t charles@directory.local 'sudo python3 -I -B /usr/local/lib/grenville-auth/auth.py --set-password && sudo systemctl restart grenville-auth'
```

## Deployment files

- `auth.py` and `../invite.html` live in `/usr/local/lib/grenville-auth/`. The service uses Debian packages `python3-argon2` and `python3-waitress`.
- `grenville-auth.service` lives in `/etc/systemd/system/`. The root-only password hash lives at `/etc/grenville-auth/password.hash`.
- The static site lives in `/srv/grenville-download/site/`. The ZIP lives in its parent directory. Keep server code and configuration outside the site directory.
- `Caddyfile.template` represents `/etc/caddy/Caddyfile` with the old share path replaced by `__LEGACY__`. Preserve the actual path on the Pi when updating the routes.
- When changing builds, update the filename in the Caddyfile and `../index.html`, including the build label, sizes and SHA-256 checksum. Validate the Caddyfile before restarting Caddy.
