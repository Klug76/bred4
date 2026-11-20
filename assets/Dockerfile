FROM golang:1.22 AS build
ARG VERSION=dev
WORKDIR /src

COPY go.mod go.sum ./
RUN go mod download

COPY . .
RUN go build -ldflags "-s -w -X main.version=${VERSION}" -o /out/app ./cmd/app

FROM alpine:3.19
RUN adduser -D app && apk add --no-cache ca-certificates
COPY --from=build /out/app /usr/local/bin/app
USER app
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/app"]
