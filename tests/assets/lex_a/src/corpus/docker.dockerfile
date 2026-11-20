FROM golang:1.22 AS build
# Build stage
ARG VERSION=dev
ENV CGO_ENABLED=0 GOOS=linux
WORKDIR /src

COPY go.mod go.sum ./
RUN go mod download

COPY . .
RUN go build -ldflags "-s -w -X main.version=${VERSION}" -o /out/app ./cmd/app

FROM alpine:3.19
# Runtime stage
LABEL org.opencontainers.image.title="sample"
RUN adduser -D app && apk add --no-cache ca-certificates
COPY --from=build /out/app /usr/local/bin/app
USER app
EXPOSE 8080
HEALTHCHECK --interval=30s CMD wget -qO- http://localhost:8080/health || exit 1
ENTRYPOINT ["/usr/local/bin/app"]
CMD ["--verbose"]
