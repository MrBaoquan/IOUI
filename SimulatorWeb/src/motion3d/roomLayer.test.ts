import { describe, expect, it } from 'vitest';
import { RoomLayer } from './roomLayer';

describe('room layout is presentation only', () => {
  it('keeps cinema seating clear of the ride boarding structure and isolation gate',()=>{
    const room=new RoomLayer();room.setLayout('premium');room.setAuditorium(true);
    room.setVenueMode('track');
    expect(room.group.getObjectByName('Boarding landing and stairs')!.visible).toBe(false);
    expect(room.group.getObjectByName('Track isolation glass door')!.visible).toBe(false);
    room.setAuditorium(false);
    expect(room.group.getObjectByName('Boarding landing and stairs')!.visible).toBe(true);
    expect(room.group.getObjectByName('Track isolation glass door')!.visible).toBe(true);
    room.dispose();
  });
  it('preserves door world geometry and feedback through every layout', () => {
    const room = new RoomLayer();
    room.setDoorOpen(43);
    room.group.updateMatrixWorld(true);
    const before: number[][] = [];
    room.group.traverse(object => before.push(object.matrixWorld.toArray()));
    for (const layout of ['premium', 'theater', 'exhibition', 'service'] as const) {
      room.setLayout(layout);
      room.group.updateMatrixWorld(true);
      const after: number[][] = [];
      room.group.traverse(object => after.push(object.matrixWorld.toArray()));
      expect(after).toEqual(before);
    }
    room.dispose();
  });

  it('removes isolation hardware only in direct boarding mode and preserves feedback position', () => {
    const room = new RoomLayer();
    room.setDoorOpen(72);
    const gate = room.group.getObjectByName('Track isolation glass door')!;
    const positions = gate.children.map(child => child.position.toArray());
    room.setVenueMode('direct');
    expect(gate.visible).toBe(false);
    expect(room.group.getObjectByName('Boarding landing and stairs')!.position.z).toBe(-5.2);
    room.setVenueMode('track');
    expect(gate.visible).toBe(true);
    expect(room.group.getObjectByName('Boarding landing and stairs')!.position.z).toBe(0);
    expect(gate.children.map(child => child.position.toArray())).toEqual(positions);
    room.dispose();
  });

  it('changes scenery visibility without allocating replacement meshes', () => {
    const room = new RoomLayer();
    const visibleObjects = () => {
      let count = 0;
      room.group.traverseVisible(() => count++);
      return count;
    };
    const full = visibleObjects();
    room.setLayout('exhibition');
    const open = visibleObjects();
    room.setLayout('service');
    expect(visibleObjects()).toBeLessThan(open);
    expect(open).toBeLessThan(full);
    room.setLayout('theater');
    expect(visibleObjects()).toBe(full);
    room.dispose();
  });
});
