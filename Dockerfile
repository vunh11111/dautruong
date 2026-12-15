FROM node:22-bookworm-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY Makefile ./
COPY common ./common
COPY server ./server
COPY gateway/package.json gateway/package-lock.json ./gateway/
COPY gateway/gateway.js ./gateway/gateway.js
COPY data/questions.txt ./data/questions.txt
COPY web ./web
COPY deploy/start-render.sh ./deploy/start-render.sh

RUN make && cd gateway && npm ci --omit=dev && chmod +x /app/deploy/start-render.sh

ENV ACCOUNT_FILE=/var/data/account.txt
ENV QUESTIONS_FILE=/app/data/questions.txt
ENV PORT=10000
EXPOSE 10000

CMD ["/app/deploy/start-render.sh"]
