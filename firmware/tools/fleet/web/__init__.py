"""Веб-интерфейс tools/fleet (сервер + фронтенд), без внешних зависимостей.

Слои:
  web/backend.py  — общий бэкенд поверх ядра CLI (RealBackend; FakeBackend —
                    тестовая фикстура веб-слоя);
  web/server.py   — HTTP-сервер (http.server) и JSON API;
  web/static/     — фронтенд (один index.html, HTML+CSS+JS без сборщика).
"""
