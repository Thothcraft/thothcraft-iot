"""Adapter for Whispy Example 2. Never claim a buffered location as a detection."""
import datetime
import json
import logging
import socket
import threading
import time
from collections import deque
from pathlib import Path

import numpy as np
from scipy.spatial.transform import Rotation
from calibration import calibrate

RUN = Path('/run/thoth-location')
ROOT = Path.home()/'.thoth/localization'


class Room:
    def __init__(self, root=ROOT):
        root.mkdir(mode=0o700, parents=True, exist_ok=True)
        self.file = root/'profile.json'
        self.profile = json.loads(self.file.read_text()) if self.file.exists() else {}
        self.frames = deque(maxlen=10)
        self.config = None
        self.event = None
        self.cutoff = 0

    def save(self):
        tmp = self.file.with_suffix('.tmp')
        tmp.write_text(json.dumps(self.profile, allow_nan=False))
        tmp.replace(self.file)
        self.frames.clear()
        self.event = None
        self.cutoff = time.monotonic()

    def project(self, xy):
        p = self.profile
        r, theta = np.hypot(*xy), np.arctan2(*xy)
        dr, angle = p['bias']
        local = (r+dr)*np.array([np.sin(theta+angle), np.cos(theta+angle), 0])
        return Rotation.from_euler('z', p['pose'][3], degrees=True).apply(local)[:2]+p['pose'][:2]

    def ingest(self, packet):
        header, raw = packet.split(b'\n', 1)
        h = json.loads(header)
        cfg = h['config']
        if h['time'] <= self.cutoff or time.monotonic()-h['time'] > 1:
            return
        if cfg != self.config:
            self.config = cfg
            self.frames.clear()
            self.event = None
            if self.profile and self.profile['config'] != cfg:
                self.profile = {}
                self.save()
                return
        if cfg['rx_mask'] != 7:
            return
        arr = np.frombuffer(raw, '<u2').reshape(3,cfg['num_chirps_per_frame'],cfg['num_samples_per_chirp'])
        xy = h['location'][::-1]
        observed = bool(h['detection']['detected'] and None not in xy and np.isfinite(xy).all())
        h['observed'] = observed
        if observed:
            h['xy'] = xy
            h['range_m'] = float(np.hypot(*xy))
            h['azimuth_deg'] = float(np.degrees(np.arctan2(*xy)))
            if 'bias' in self.profile:
                x,y = self.project(xy)
                h['track'] = dict(id=1,x=x,y=y,observed=True)
                stamp = datetime.datetime.now(datetime.timezone.utc)
                room = self.profile['room_id']
                self.event = dict(id=f'room1-{room}-{int(stamp.timestamp()/60)}',
                    ts=stamp.isoformat(),kind='position',device='room1',label=room,
                    detail=json.dumps(dict(x=round(x,3),y=round(y,3),unit='m')))
        self.frames.append((h,arr))

    def command(self, b):
        op = b['op']
        p = self.profile
        now = time.monotonic()
        recent = [f for f in self.frames if now-f[0]['time'] < 2.5]
        fresh = bool(recent and now-recent[-1][0]['time'] < .6)
        if op != 'live' and not fresh:
            raise ValueError('No fresh three-RX frames. Start the radar stream.')
        if op == 'configure':
            dims,pose = b['dimensions_m'],b['pose']
            if len(dims)!=2 or len(pose)!=6 or not np.isfinite(dims+pose).all() or min(dims)<=0:
                raise ValueError('Invalid room dimensions or pose')
            if any(pose[4:]):
                raise ValueError('Example 2 requires a level radar. Pitch and roll must be zero.')
            self.profile = p = dict(room_id=str(b['room_id']).strip()[:80] or 'Room1',
                dimensions_m=dims,pose=pose,config=self.config,marks=[],tests=[])
        elif op != 'live':
            if not p:
                raise ValueError('Set room and radar pose first')
            if op == 'fit':
                if len(p['marks']) < 3:
                    raise ValueError('Mark at least three distinct positions')
                measured,truth = map(np.asarray,zip(*p['marks']))
                relative = truth-p['pose'][:2]
                local = Rotation.from_euler('z', -p['pose'][3],degrees=True).apply(
                    np.column_stack([relative,np.zeros(len(relative))]))[:,:2]
                p['bias'] = calibrate(measured,local).tolist()
                p['tests'] = []
            elif op in ('mark','background','validate'):
                if len(recent)<5:
                    raise ValueError('Wait for five new frames')
                name = f'{op}-{time.time_ns()}.npz'
                observed = [h for h,_ in recent if h['observed']]
                if op != 'background':
                    point = np.asarray(b['point'],float)
                    if point.shape!=(2,) or not np.isfinite(point).all() or (point<0).any() or (point>p['dimensions_m']).any():
                        raise ValueError('Point outside room')
                    if 'background' not in p:
                        raise ValueError('Record the empty room first')
                    if any(np.linalg.norm(point-q)<.1 for _,q in p['marks']):
                        raise ValueError('Choose a point away from calibration positions')
                    if op=='mark' and len(observed)<3:
                        raise ValueError('Need three confirmed detections. Move slightly at the point.')
                    if op=='validate' and 'bias' not in p:
                        raise ValueError('Fit calibration first')
                np.savez(self.file.parent/name,raw=np.stack([a for _,a in recent]),
                         metadata=json.dumps(dict(request=b,pose=p['pose'],room=p['room_id'],
                         frames=[h for h,_ in recent])))
                if op=='background':
                    p.update(background=name,marks=[],tests=[])
                    p.pop('bias',None)
                elif op=='mark':
                    p['marks'].append([np.median([h['xy'] for h in observed],axis=0).tolist(),point.tolist()])
                    p.pop('bias',None)
                    p['tests']=[]
                else:
                    errors=[float(np.linalg.norm(self.project(h['xy'])-point)) for h in observed]
                    p['tests'].append([len(recent),errors])
            else:
                raise ValueError('Unknown operation')
        if op!='live':
            self.save()
            fresh=False
        metrics=None
        if p.get('tests'):
            total=sum(t[0] for t in p['tests'])
            e=np.array([v for _,errors in p['tests'] for v in errors])
            metrics=dict(availability=len(e)/total,stationary_within_50cm=int(sum(e<.5))/total)
            if len(e):
                metrics.update(mae_m=float(e.mean()),rmse_m=float(np.sqrt(np.mean(e**2))),p95_m=float(np.percentile(e,95)))
        track=recent[-1][0].get('track') if fresh else None
        status=('No fresh radar frames' if not fresh else 'Set room pose' if not p else
                'Capture empty room' if 'background' not in p else 'Calibration required' if 'bias' not in p
                else 'Observed' if track else 'No confirmed detection')
        return dict(status=status,dimensions_m=p.get('dimensions_m'),marks=len(p.get('marks',[])),
                    metrics=metrics,tracks=[track] if track else [],event=self.event if track else None,
                    bias=p.get('bias'),config=self.config)


if __name__=='__main__':
    import uvicorn
    from fastapi import FastAPI, HTTPException
    room=Room()
    lock=threading.Lock()
    app=FastAPI()

    @app.post('/location')
    def command(body:dict):
        with lock:
            try:
                return room.command(body)
            except (KeyError,TypeError,ValueError) as exc:
                raise HTTPException(422,str(exc))

    def receive():
        path=RUN/'adc'
        path.unlink(missing_ok=True)
        sock=socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM)
        sock.bind(str(path))
        while True:
            packet=sock.recv(200000)
            try:
                with lock:
                    room.ingest(packet)
            except Exception:
                logging.exception('Rejected radar frame')

    threading.Thread(target=receive,daemon=True).start()
    uvicorn.run(app,uds=str(RUN/'api'),access_log=False)
