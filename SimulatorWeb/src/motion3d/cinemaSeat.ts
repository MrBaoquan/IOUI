import * as THREE from 'three';
import { RoundedBoxGeometry } from 'three/examples/jsm/geometries/RoundedBoxGeometry.js';

/** Upholstered seat assembly in metres. Local front is -Z; all parts move with the platform. */
export function createCinemaSeat(track: <T extends { dispose(): void }>(resource: T) => T): THREE.Group {
  const group = new THREE.Group();
  group.name = 'Upholstered cinema recliner';
  const upholstery = track(new THREE.MeshStandardMaterial({ color: 0x632f39, roughness: 0.88 }));
  const inset = track(new THREE.MeshStandardMaterial({ color: 0x854653, roughness: 0.94 }));
  const shell = track(new THREE.MeshStandardMaterial({ color: 0x141c25, roughness: 0.43, metalness: 0.25 }));
  const metal = track(new THREE.MeshStandardMaterial({ color: 0x6b7882, roughness: 0.3, metalness: 0.75 }));
  const rounded = (w: number, h: number, d: number, r: number) => track(new RoundedBoxGeometry(w, h, d, 3, r));
  const part = (geometry: THREE.BufferGeometry, material: THREE.Material, x: number, y: number, z: number) => {
    const mesh = new THREE.Mesh(geometry, material);
    mesh.position.set(x, y, z); group.add(mesh); return mesh;
  };
  // Adult-scale cinema proportions: 0.74m bay, 0.48m cushion, 1.30m back.
  part(rounded(0.54, 0.16, 0.57, 0.065), upholstery, 0, 0.46, -0.05);
  part(rounded(0.57, 0.87, 0.15, 0.065), shell, 0, 0.88, 0.28).rotation.x = -0.13;
  part(rounded(0.47, 0.70, 0.12, 0.055), upholstery, 0, 0.88, 0.18).rotation.x = -0.13;
  part(rounded(0.35, 0.18, 0.10, 0.04), inset, 0, 1.20, 0.12);
  part(rounded(0.40, 0.12, 0.11, 0.035), inset, 0, 0.64, 0.10);
  part(rounded(0.49, 0.19, 0.48, 0.045), shell, 0, 0.29, 0.01);
  part(rounded(0.41, 0.08, 0.31, 0.025), shell, 0, 0.22, -0.28);
  for (const x of [-0.31, 0.31]) {
    part(rounded(0.09, 0.28, 0.50, 0.035), shell, x, 0.49, 0.02);
    part(rounded(0.10, 0.07, 0.49, 0.03), upholstery, x, 0.67, -0.01);
    const cup = part(track(new THREE.TorusGeometry(0.028, 0.007, 6, 16)), metal, x, 0.71, -0.17);
    cup.rotation.x = Math.PI / 2;
    part(track(new THREE.CylinderGeometry(0.023,0.023,0.008,16)), shell, x, 0.705, -0.17);
    // Seat-side air nozzle / service grille; decorative housing, never a separate output.
    for(let i=0;i<3;i++) part(rounded(0.004,0.012,0.045,0.002),metal,x+Math.sign(x)*0.047,0.46+i*0.025,-0.12);
  }
  // Boxed load-bearing pedestal connects the seat pan to the row frame without exposed stick legs.
  part(rounded(0.38,0.22,0.36,0.03),shell,0,0.11,0.045);
  part(rounded(0.47,0.035,0.43,0.012),metal,0,0.018,0.045);
  // Piping on the upholstered back gives a legible finished edge in rear auditorium views.
  for(const x of [-0.22,0.22]) part(rounded(0.009,0.58,0.012,0.003),inset,x,0.90,0.365);
  return group;
}
