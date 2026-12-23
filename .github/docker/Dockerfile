# syntax=docker/dockerfile:1

ARG BASE=ghcr.io/telegramdesktop/tdesktop/centos_env@sha256:e823c87dfeb6c9cbccdb1a06ac26c94db5018b5c0697985e4f86cc0f2804439f
FROM ${BASE}

USER root

COPY protobuf-install.tar.gz /tmp/protobuf-install.tar.gz
RUN tar -xzf /tmp/protobuf-install.tar.gz -C / && rm -f /tmp/protobuf-install.tar.gz

USER user
WORKDIR /usr/src/tdesktop
