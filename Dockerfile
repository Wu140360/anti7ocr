# syntax=docker/dockerfile:1
# Stage 1: compile the single C++17 binary (no runtime, no package manager at run time).
FROM gcc:13-bookworm AS builder
WORKDIR /src
COPY Makefile ./
COPY src/ ./src/
COPY include/ ./include/
RUN make -j"$(nproc)"

# Stage 2: minimal runtime. Only the binary + fonts + configs + pinyin data.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
        tesseract-ocr tesseract-ocr-chi-tra webp ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY --from=builder /src/anti7ocr /app/anti7ocr
COPY configs/ /app/configs/
COPY fonts/ /app/fonts/
COPY data/ /app/data/
RUN mkdir -p /app/outputs && chmod +x /app/anti7ocr
ENV ANTI7OCR_ROOT=/app \
    ANTI7OCR_TESSERACT_LANG=chi_tra+eng \
    ANTI7OCR_PORT=8080
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
    CMD ["/app/anti7ocr", "preset", "list"]
ENTRYPOINT ["/app/anti7ocr"]
CMD ["serve", "--port", "8080", "--output-dir", "/app/outputs"]
