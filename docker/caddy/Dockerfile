FROM caddy:2.9-builder AS builder

RUN xcaddy build \
    --with github.com/mholt/caddy-webdav

FROM caddy:2.9-alpine

RUN apk add --no-cache python3

COPY --from=builder /usr/bin/caddy /usr/bin/caddy

# Create a directory for file uploads
RUN mkdir -p /data/files && \
    chmod 777 /data/files

COPY Caddyfile /etc/caddy/Caddyfile
COPY assemble.py /usr/local/bin/quicftp-assemble.py
COPY entrypoint.sh /usr/local/bin/entrypoint.sh
RUN chmod +x /usr/local/bin/entrypoint.sh /usr/local/bin/quicftp-assemble.py

WORKDIR /data

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
