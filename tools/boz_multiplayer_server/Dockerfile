FROM golang:1.26.5-alpine AS build

WORKDIR /src

COPY go.mod go.sum ./
RUN go mod download

COPY *.go ./
RUN go test ./... && CGO_ENABLED=0 GOOS=linux go build -trimpath -ldflags="-s -w" -o /boz-multiplayer-server .
# A new status volume takes the owner of this directory.
RUN mkdir /status

FROM scratch

COPY --from=build /boz-multiplayer-server /boz-multiplayer-server
COPY licenses /licenses
COPY --from=build --chown=65532:65532 /status /status

USER 65532:65532

EXPOSE 3074/tcp 3478-3479/udp 40000-40127/udp

ENTRYPOINT ["/boz-multiplayer-server"]
CMD ["--bind", "0.0.0.0"]
