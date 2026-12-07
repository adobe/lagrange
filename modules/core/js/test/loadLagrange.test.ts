/*
 * Copyright 2026 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */

import { describe, test, expect, vi, afterEach } from "vitest";
import type { Lagrange } from "../src/types.js";

type LoaderModule = typeof import("../src/loadLagrange.node.js");
type CoreLoaderModule = typeof import("../src/loadLagrange.js");

// Fresh module graph per test so the shared-instance cache starts empty.
async function freshLoader(): Promise<LoaderModule> {
  vi.resetModules();
  return import("../src/loadLagrange.node.js");
}

async function freshCoreLoader(): Promise<CoreLoaderModule> {
  vi.resetModules();
  return import("../src/loadLagrange.js");
}

function makeTriangleMesh(lagrange: Lagrange) {
  const mesh = new lagrange.core.SurfaceMesh(3);
  mesh.addVertex([0, 0, 0]);
  mesh.addVertex([1, 0, 0]);
  mesh.addVertex([0, 1, 0]);
  mesh.addTriangle(0, 1, 2);
  return mesh;
}

afterEach(() => {
  vi.restoreAllMocks();
});

describe("loadLagrange", () => {
  test("returns the same instance for repeated and concurrent calls", async () => {
    const { loadLagrange } = await freshLoader();
    const [a, b] = await Promise.all([loadLagrange(), loadLagrange()]);
    const c = await loadLagrange({ shared: true });
    expect(a).toBe(b);
    expect(a).toBe(c);
  });

  test("shared instance accepts objects created through another reference", async () => {
    const { loadLagrange } = await freshLoader();
    const a = await loadLagrange();
    const b = await loadLagrange();
    const mesh = makeTriangleMesh(a);
    try {
      expect(() => b.core.computeVertexNormal(mesh)).not.toThrow();
    } finally {
      mesh.delete();
    }
  });

  test("shared: false creates isolated instances", async () => {
    const { loadLagrange } = await freshLoader();
    const shared = await loadLagrange();
    const isolatedA = await loadLagrange({ shared: false });
    const isolatedB = await loadLagrange({ shared: false });
    expect(isolatedA).not.toBe(shared);
    expect(isolatedA).not.toBe(isolatedB);

    const mesh = makeTriangleMesh(isolatedA);
    try {
      expect(mesh.getNumVertices()).toBe(3);
      expect(() => shared.core.computeVertexNormal(mesh)).toThrow();
    } finally {
      mesh.delete();
    }
  });

  test("applies moduleOverrides on initial and isolated loads, and warns when ignored", async () => {
    const { createLoader } = await freshCoreLoader();
    const warnSpy = vi.spyOn(console, "warn").mockImplementation(() => {});
    const defaultLocate = vi.fn((path: string, prefix: string) => prefix + path);
    const load = createLoader({ locateFile: defaultLocate });

    // Default overrides apply on first load and do not warn on repeated default calls.
    const first = await load();
    expect(defaultLocate).toHaveBeenCalled();
    expect(warnSpy).not.toHaveBeenCalled();

    const second = await load();
    const third = await load({ moduleOverrides: {} });
    const fourth = await load({ moduleOverrides: { locateFile: undefined } });
    expect(second).toBe(first);
    expect(third).toBe(first);
    expect(fourth).toBe(first);
    expect(warnSpy).not.toHaveBeenCalled();

    // Non-empty moduleOverrides on an already-initialized shared instance warn and are ignored.
    const ignoredLocate = vi.fn((path: string, prefix: string) => prefix + path);
    const fifth = await load({ moduleOverrides: { locateFile: ignoredLocate } });
    expect(fifth).toBe(first);
    expect(ignoredLocate).not.toHaveBeenCalled();
    expect(warnSpy).toHaveBeenCalledTimes(1);

    // Isolated loads always apply moduleOverrides without warning.
    const isolatedLocate = vi.fn((path: string, prefix: string) => prefix + path);
    const isolated = await load({ shared: false, moduleOverrides: { locateFile: isolatedLocate } });
    expect(isolated).not.toBe(first);
    expect(isolatedLocate).toHaveBeenCalled();
    expect(warnSpy).toHaveBeenCalledTimes(1);
  });

  test("applies moduleOverrides on first shared call", async () => {
    const { loadLagrange } = await freshLoader();
    const warnSpy = vi.spyOn(console, "warn").mockImplementation(() => {});
    const initialLocate = vi.fn((path: string, prefix: string) => prefix + path);
    await loadLagrange({ moduleOverrides: { locateFile: initialLocate } });
    expect(initialLocate).toHaveBeenCalled();
    expect(warnSpy).not.toHaveBeenCalled();
  });

  test("failed shared load rejects concurrent callers and is not cached", async () => {
    const { loadLagrange } = await freshLoader();
    vi.spyOn(console, "error").mockImplementation(() => {});
    vi.spyOn(console, "warn").mockImplementation(() => {});
    const [r1, r2] = await Promise.allSettled([
      loadLagrange({ moduleOverrides: { locateFile: () => "/nonexistent/lagrange.wasm" } }),
      loadLagrange(),
    ]);
    expect(r1.status).toBe("rejected");
    expect(r2.status).toBe("rejected");
    const lagrange = await loadLagrange();
    expect(lagrange.core).toBeDefined();
  });

  test("warns on subsequent shared calls after onAbort and chains user onAbort", async () => {
    let capturedOnAbort: ((what: unknown) => void) | undefined;
    vi.resetModules();
    vi.doMock("../lagrange.js", () => ({
      default: vi.fn(async (overrides?: Record<string, unknown>) => {
        capturedOnAbort = overrides?.onAbort as ((what: unknown) => void) | undefined;
        return {};
      }),
    }));

    try {
      const { loadLagrange } = await import("../src/loadLagrange.node.js");
      const warnSpy = vi.spyOn(console, "warn").mockImplementation(() => {});
      const userOnAbort = vi.fn();

      const shared = await loadLagrange({ moduleOverrides: { onAbort: userOnAbort } });
      expect(capturedOnAbort).toBeTypeOf("function");
      expect(warnSpy).not.toHaveBeenCalled();

      capturedOnAbort!("OOM");
      expect(userOnAbort).toHaveBeenCalledWith("OOM");

      const again = await loadLagrange();
      expect(again).toBe(shared);
      expect(warnSpy).toHaveBeenCalledTimes(1);

      const isolated = await loadLagrange({ shared: false });
      expect(isolated).not.toBe(shared);
      expect(warnSpy).toHaveBeenCalledTimes(1);
    } finally {
      vi.doUnmock("../lagrange.js");
    }
  });
});
