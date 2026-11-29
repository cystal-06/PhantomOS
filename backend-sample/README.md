# PhantomOS Sample Backend Services

- `src/PhantomBackendServer.java`: Built-in high-concurrency Java HTTP/REST service (compiled automatically into `backend.squashfs` via `scripts/fetch-backend.sh`), storing data on RAM Disk (`/var/lib/data`) and logs on `/var/log/backend`.
- `spring-boot/`: Standard Spring Boot 3 REST template. To deploy your own Spring Boot JAR inside PhantomOS:
  1. Copy `your-app.jar` to `/var/lib/data/app.jar` (inside RAM Disk) or `/opt/backend/app/custom.jar`.
  2. Run `phantom-backend restart` (or toggle from **Backend Lab** -> Start Backend).
